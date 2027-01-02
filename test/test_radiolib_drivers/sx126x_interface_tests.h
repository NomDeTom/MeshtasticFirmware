#pragma once

// SX126xInterface's staged TX on a CH341 host, in src/mesh/SX126xInterface.cpp, run against RecordingHal.
//
// On that host the payload goes into the chip's buffer before the channel scan, and launchTransmit() then skips writing
// it. That is only right while the chip keeps its buffer: when the scan's standby fails, the chip has lost its state,
// isChannelActive() reports the channel free, and the launch that follows must write the payload again. Otherwise
// it keys up on whatever the buffer holds.
//
// The same goes for a frame that lands on the staged payload after the last look for one. The scan's own standby either
// reads it out, if its interrupt is pending by then, or leaves it unread: the payload must be written again in both cases.

#include "RecordingHal.h"
#include "TestUtil.h"
#include "lr20x0_interface_tests.h" // RecordingLockingHal
#include "mesh/SX1262Interface.h"
#include "platform/portduino/PortduinoGlue.h"
#include "sx126x_tests.h"

static constexpr uint32_t SX126X_TEST_IRQ_PIN = 7;

class TestSx1262Interface : public SX1262Interface
{
  public:
    explicit TestSx1262Interface(RecordingLockingHal *hal)
        : SX1262Interface(hal, 1, SX126X_TEST_IRQ_PIN, RADIOLIB_NC, RADIOLIB_NC)
    {
        sx126xFraming(module);
    }

    // What begin() does to the modelled chip, and what it returns
    std::function<int16_t()> onBegin;
    int begins = 0;

    bool scan(meshtastic_MeshPacket *p)
    {
        scanForTx = p;
        const bool active = isChannelActive();
        scanForTx = nullptr;
        return active;
    }

    // startSend() less its queue and interrupt handling
    int16_t sendNow(meshtastic_MeshPacket *p)
    {
        const int16_t res = launchTransmit(beginSending(p));
        sendingPacket = nullptr; // the packet is the test's: completeSending() must not release it to the pool
        return res;
    }

    bool recover() { return maybeRecoverChipStateLoss(); }

    using SX1262Interface::startReceive;
    // SX126xInterface's overrides are private; these still dispatch to them
    using RadioLibInterface::rxFrameOverlapsTxStage;
    using RadioLibInterface::stageTxEarly;

    // Runs from the scan's standby, which handles a pending interrupt before it stops RX
    void atNextStandby(std::function<void()> f)
    {
        pendingIrq = std::move(f);
        notify(ISR_RX, true);
    }
    bool standbyRan() const { return !pendingIrq; }

    void forgetRecoveryAttempts()
    {
        lastChipRecoveryMs = 0;
        chipRecoveryFailures = 0;
    }

  protected:
    // The tests stand in for handleReceiveInterrupt(), which needs a router behind it
    void onNotify(uint32_t) override
    {
        if (pendingIrq)
            pendingIrq();
        pendingIrq = nullptr;
    }

    int16_t beginChip(bool) override
    {
        begins++;
        return onBegin ? onBegin() : RADIOLIB_ERR_NONE;
    }

  private:
    std::function<void()> pendingIrq;
};

static meshtastic_MeshPacket sx126xTestPacket()
{
    meshtastic_MeshPacket p = meshtastic_MeshPacket_init_zero;
    p.which_payload_variant = meshtastic_MeshPacket_encrypted_tag;
    p.from = 0x11223344;
    p.to = 0xFFFFFFFF;
    p.id = 0x55667788;
    p.encrypted.size = 20;
    memset(p.encrypted.bytes, 0xA5, p.encrypted.size);
    return p;
}

// One interface for the whole suite, for the reasons given at lr20x0Interface(). Returned with the modem configured and
// one packet sent in full, which is what lets later scans stage a payload.
static TestSx1262Interface &sx126xInterface(RecordingHal &hal)
{
    static RecordingLockingHal lockingHal(hal);
    static TestSx1262Interface *iface = [] {
        config.lora.region = meshtastic_Config_LoRaConfig_RegionCode_US;
        config.lora.use_preset = true;
        initRegion();
        return new TestSx1262Interface(&lockingHal);
    }();
    portduino_config.lora_spi_dev = "ch341";
    sx126xAnswerLora(hal);
    // No frame arriving, and every CAD finishes with a clear channel
    hal.reply({RADIOLIB_SX126X_CMD_GET_IRQ_STATUS}, 0x04, {0x04, 0x04, 0x00, RADIOLIB_SX126X_IRQ_CAD_DONE});
    hal.irqPin = SX126X_TEST_IRQ_PIN;
    iface->onBegin = nullptr;
    iface->forgetRecoveryAttempts();
    TEST_ASSERT_TRUE(iface->reconfigure());
    meshtastic_MeshPacket first = sx126xTestPacket();
    first.id = 1;
    TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, iface->sendNow(&first));
    iface->begins = 0;
    hal.transactions.clear();
    return *iface;
}

// The chip refuses SetStandby until something puts it right
static void sx126xFailStandby(RecordingHal &hal)
{
    hal.reply({RADIOLIB_SX126X_CMD_SET_STANDBY}, RADIOLIB_SX126X_STATUS_CMD_FAILED);
}

static void sx126xAcceptStandby(RecordingHal &hal)
{
    hal.replies.erase(std::remove_if(hal.replies.begin(), hal.replies.end(),
                                     [](const RecordingHal::Reply &r) {
                                         return r.prefix == std::vector<uint8_t>{RADIOLIB_SX126X_CMD_SET_STANDBY};
                                     }),
                      hal.replies.end());
}

// Scans, checks that the payload was staged and the channel reported free, then sends and checks that the launch wrote
// the payload (rewritten) or relied on the stage (!rewritten).
static void sx126xSendAfterScan(RecordingHal &hal, TestSx1262Interface &iface, meshtastic_MeshPacket &p, bool rewritten)
{
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(1, hal.count({RADIOLIB_SX126X_CMD_WRITE_BUFFER}), "the scan did not stage the payload");
    hal.transactions.clear();
    TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, iface.sendNow(&p));
    TEST_ASSERT_EQUAL_UINT32(1, hal.count({RADIOLIB_SX126X_CMD_SET_TX}));
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(rewritten ? 1 : 0, hal.count({RADIOLIB_SX126X_CMD_WRITE_BUFFER}),
                                     rewritten ? "sent from a buffer the chip has lost" : "staged payload written twice");
}

// The shortcut itself: on a healthy chip the payload is written once, by the scan, and the launch does not repeat it.
static void test_sx126x_ch341_launch_uses_the_staged_payload()
{
    RecordingHal &hal = freshHal();
    auto &iface = sx126xInterface(hal);
    meshtastic_MeshPacket p = sx126xTestPacket();
    TEST_ASSERT_FALSE(iface.scan(&p));
    TEST_ASSERT_EQUAL_INT(0, iface.begins);
    sx126xSendAfterScan(hal, iface, p, false);
}

static void test_sx126x_ch341_launch_rewrites_the_payload_after_a_reinit_in_the_scan()
{
    RecordingHal &hal = freshHal();
    auto &iface = sx126xInterface(hal);
    sx126xFailStandby(hal);
    iface.onBegin = [&hal]() -> int16_t {
        sx126xAcceptStandby(hal);
        return RADIOLIB_ERR_NONE;
    };
    meshtastic_MeshPacket p = sx126xTestPacket();
    TEST_ASSERT_FALSE(iface.scan(&p));
    TEST_ASSERT_EQUAL_INT(1, iface.begins);
    sx126xSendAfterScan(hal, iface, p, true);
}

// A second loss within the recovery throttle gets no re-init, so nothing on that path may be relied on to drop the stage.
static void test_sx126x_ch341_launch_rewrites_the_payload_when_recovery_is_throttled()
{
    RecordingHal &hal = freshHal();
    auto &iface = sx126xInterface(hal);
    TEST_ASSERT_TRUE(iface.recover()); // starts the throttle window
    meshtastic_MeshPacket before = sx126xTestPacket();
    before.id = 2;
    TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, iface.sendNow(&before)); // staging needs a full send since the re-init
    iface.begins = 0;
    hal.transactions.clear();

    sx126xFailStandby(hal);
    meshtastic_MeshPacket p = sx126xTestPacket();
    TEST_ASSERT_FALSE(iface.scan(&p));
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, iface.begins, "recovery was not throttled");
    sx126xAcceptStandby(hal); // the chip came back by itself, with an empty buffer
    sx126xSendAfterScan(hal, iface, p, true);
}

static void test_sx126x_ch341_launch_rewrites_the_payload_when_the_reinit_fails()
{
    RecordingHal &hal = freshHal();
    auto &iface = sx126xInterface(hal);
    sx126xFailStandby(hal);
    iface.onBegin = []() -> int16_t { return RADIOLIB_ERR_CHIP_NOT_FOUND; };
    meshtastic_MeshPacket p = sx126xTestPacket();
    TEST_ASSERT_FALSE(iface.scan(&p));
    TEST_ASSERT_EQUAL_INT(1, iface.begins);
    sx126xAcceptStandby(hal);
    sx126xSendAfterScan(hal, iface, p, true);
}

// reinitChip() drops the stage whoever calls it: trySetStandby() can handle a pending interrupt, and recover the chip
// there, between the stage and the scan.
static void test_sx126x_ch341_reinit_drops_a_staged_payload()
{
    RecordingHal &hal = freshHal();
    auto &iface = sx126xInterface(hal);
    meshtastic_MeshPacket p = sx126xTestPacket();
    TEST_ASSERT_FALSE(iface.scan(&p));
    const size_t staged = hal.count({RADIOLIB_SX126X_CMD_WRITE_BUFFER});
    TEST_ASSERT_TRUE(iface.recover());
    TEST_ASSERT_EQUAL_UINT32(staged, hal.count({RADIOLIB_SX126X_CMD_WRITE_BUFFER}));
    sx126xSendAfterScan(hal, iface, p, true);
}

// Where RX puts the payload of sx126xTestPacket() on a buffer RX has not written to yet: just behind the write point
static constexpr size_t SX126X_TEST_FRAME_LEN = sizeof(PacketHeader) + 20;
static constexpr uint8_t SX126X_TEST_STAGE_BASE = 256 - SX126X_TEST_FRAME_LEN;

// Scans while a frame arrives after the last look for one, and checks where the payload was last written and where the
// launch sends from. The frame starts at offset 0, as the first after an RX start does. readOut: the standby handled its
// interrupt, and so knows where it lies; otherwise only its header flag shows that it was there.
static void sx126xScanOverFrame(RecordingHal &hal, TestSx1262Interface &iface, bool early, bool readOut, uint8_t rxLength,
                                bool overwritten)
{
    meshtastic_MeshPacket p = sx126xTestPacket();
    hal.reply({RADIOLIB_SX126X_CMD_GET_RX_BUFFER_STATUS}, 0x04, {0x04, 0x04, rxLength, 0x00});
    iface.startReceive();
    hal.transactions.clear();
    if (early) {
        iface.stageTxEarly(&p);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(1, hal.count({RADIOLIB_SX126X_CMD_WRITE_BUFFER, SX126X_TEST_STAGE_BASE}),
                                         "payload not staged during the backoff");
    }
    iface.atNextStandby([&]() {
        if (readOut) {
            (void)iface.rxFrameOverlapsTxStage(rxLength);
        } else {
            const uint8_t irq = RADIOLIB_SX126X_IRQ_HEADER_VALID | RADIOLIB_SX126X_IRQ_CAD_DONE;
            hal.replies.insert(hal.replies.begin(), {{RADIOLIB_SX126X_CMD_GET_IRQ_STATUS}, 0, {0x04, 0x04, 0x00, irq}, 0x04});
        }
    });
    TEST_ASSERT_FALSE(iface.scan(&p));
    TEST_ASSERT_TRUE_MESSAGE(iface.standbyRan(), "the scan's standby did not handle the pending interrupt");
    TEST_ASSERT_EQUAL_UINT32(1, hal.count({RADIOLIB_SX126X_CMD_WRITE_BUFFER, SX126X_TEST_STAGE_BASE}));
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(overwritten ? 1 : 0, hal.count({RADIOLIB_SX126X_CMD_WRITE_BUFFER, 0x00}),
                                     overwritten ? "overwritten payload not staged again" : "intact payload staged again");
    hal.transactions.clear();
    TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, iface.sendNow(&p));
    TEST_ASSERT_EQUAL_UINT32(1, hal.count({RADIOLIB_SX126X_CMD_SET_TX}));
    TEST_ASSERT_EQUAL_UINT32(0, hal.count({RADIOLIB_SX126X_CMD_WRITE_BUFFER}));
    // A payload rewritten at 0 must not be launched from the old stage's base
    TEST_ASSERT_EQUAL_UINT32(overwritten ? 0 : 1,
                             hal.count({RADIOLIB_SX126X_CMD_SET_BUFFER_BASE_ADDRESS, SX126X_TEST_STAGE_BASE}));
}

// 240 bytes reach 20 bytes into the stage; the last frame ends one byte short of it
static void test_sx126x_ch341_early_stage_overwritten_by_a_frame_is_written_again()
{
    RecordingHal &hal = freshHal();
    sx126xScanOverFrame(hal, sx126xInterface(hal), true, true, 240, true);
}

static void test_sx126x_ch341_scan_stage_overwritten_by_a_frame_is_written_again()
{
    RecordingHal &hal = freshHal();
    sx126xScanOverFrame(hal, sx126xInterface(hal), false, true, 240, true);
}

static void test_sx126x_ch341_early_stage_is_written_again_after_an_unread_frame()
{
    RecordingHal &hal = freshHal();
    sx126xScanOverFrame(hal, sx126xInterface(hal), true, false, 240, true);
}

static void test_sx126x_ch341_scan_stage_is_written_again_after_an_unread_frame()
{
    RecordingHal &hal = freshHal();
    sx126xScanOverFrame(hal, sx126xInterface(hal), false, false, 240, true);
}

static void test_sx126x_ch341_stage_clear_of_a_frame_is_launched()
{
    RecordingHal &hal = freshHal();
    sx126xScanOverFrame(hal, sx126xInterface(hal), true, true, SX126X_TEST_STAGE_BASE, false);
}

// A busy verdict puts the send off. The early stage that an unread frame ruined must not be taken again by the next scan.
static void test_sx126x_ch341_ruined_early_stage_is_not_taken_after_a_busy_scan()
{
    RecordingHal &hal = freshHal();
    auto &iface = sx126xInterface(hal);
    meshtastic_MeshPacket p = sx126xTestPacket();
    iface.startReceive();
    iface.stageTxEarly(&p);
    iface.atNextStandby([&hal]() {
        const uint16_t irq = RADIOLIB_SX126X_IRQ_HEADER_VALID | RADIOLIB_SX126X_IRQ_CAD_DONE | RADIOLIB_SX126X_IRQ_CAD_DETECTED;
        hal.replies.insert(hal.replies.begin(), {{RADIOLIB_SX126X_CMD_GET_IRQ_STATUS},
                                                 0,
                                                 {0x04, 0x04, static_cast<uint8_t>(irq >> 8), static_cast<uint8_t>(irq & 0xFF)},
                                                 0x04});
    });
    TEST_ASSERT_TRUE_MESSAGE(iface.scan(&p), "CAD detected a preamble, interface reported the channel free");

    hal.replies.erase(hal.replies.begin()); // that frame is over and the channel is clear
    hal.transactions.clear();
    TEST_ASSERT_FALSE(iface.scan(&p));
    sx126xSendAfterScan(hal, iface, p, false); // staged afresh by this scan, and launched from there
}

static void runSx126xInterfaceTests()
{
    const std::string savedSpiDev = portduino_config.lora_spi_dev; // sx126xInterface() makes this a CH341 host
    RUN_TEST(test_sx126x_ch341_launch_uses_the_staged_payload);
    RUN_TEST(test_sx126x_ch341_launch_rewrites_the_payload_after_a_reinit_in_the_scan);
    RUN_TEST(test_sx126x_ch341_launch_rewrites_the_payload_when_recovery_is_throttled);
    RUN_TEST(test_sx126x_ch341_launch_rewrites_the_payload_when_the_reinit_fails);
    RUN_TEST(test_sx126x_ch341_reinit_drops_a_staged_payload);
    RUN_TEST(test_sx126x_ch341_early_stage_overwritten_by_a_frame_is_written_again);
    RUN_TEST(test_sx126x_ch341_scan_stage_overwritten_by_a_frame_is_written_again);
    RUN_TEST(test_sx126x_ch341_early_stage_is_written_again_after_an_unread_frame);
    RUN_TEST(test_sx126x_ch341_scan_stage_is_written_again_after_an_unread_frame);
    RUN_TEST(test_sx126x_ch341_stage_clear_of_a_frame_is_launched);
    RUN_TEST(test_sx126x_ch341_ruined_early_stage_is_not_taken_after_a_busy_scan);
    portduino_config.lora_spi_dev = savedSpiDev;
}
