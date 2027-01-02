#pragma once

// LR20x0Interface::isChannelActive() in src/mesh/LR20x0Interface.cpp, run against the modelled LR2021
// in lr2021_tests.h. The tests there pin what RadioLib sends for a given config; these pin the config
// the firmware builds. A detected preamble must be reported busy, and that needs a CAD the chip
// accepts. develop sends exit byte 0x01 from its own local CAD_EXIT_MODE_RX and is fine; an interface
// that sent RadioLib's RADIOLIB_LR2021_CAD_EXIT_MODE_RX (0x02) instead would have its scan refused
// (-706), read the error as a free channel, and transmit over live frames - 16/16 on the bench, and
// 539 scans without a busy verdict on a Mesh-Tracker X1. These tests fail on that change.
//
// applyRegulator() in the same file must send SetRegMode from STBY_RC, the only mode the LR2021 takes it in, and read
// the verdict itself so a refusal cannot fail the next command: a Mesh-Tracker X1 failed init() that way and booted
// with no radio interface.
//
// Leaving RX with standby must empty the RX FIFO: it appends, so what a cut-off frame left there is read out
// as the start of the next frame, which then fails to decode.

#include "Lr2021Model.h"
#include "RecordingHal.h"
#include "TestUtil.h"
#include "UptimeClock.h"
#include "lr2021_tests.h"
#include "mesh/LR2021Interface.h"
#include "mesh/MeshRadio.h"
#include "mesh/NodeDB.h"

// A LockingArduinoHal, as the interface requires, that forwards everything to the suite's RecordingHal.
// spiBeginTransaction() skips the base class, which takes spiLock: nothing here shares the bus.
class RecordingLockingHal : public LockingArduinoHal
{
  public:
    explicit RecordingLockingHal(RecordingHal &rec) : LockingArduinoHal(SPI, SPISettings()), rec(rec) {}

    void init() override {}
    void term() override {}
    void pinMode(uint32_t pin, uint32_t mode) override { rec.pinMode(pin, mode); }
    void digitalWrite(uint32_t pin, uint32_t value) override { rec.digitalWrite(pin, value); }
    uint32_t digitalRead(uint32_t pin) override { return rec.digitalRead(pin); }
    void attachInterrupt(uint32_t num, void (*cb)(void), uint32_t mode) override { rec.attachInterrupt(num, cb, mode); }
    void detachInterrupt(uint32_t num) override { rec.detachInterrupt(num); }
    void delay(RadioLibTime_t ms) override { rec.delay(ms); }
    void delayMicroseconds(RadioLibTime_t us) override { rec.delayMicroseconds(us); }
    RadioLibTime_t millis() override { return rec.millis(); }
    RadioLibTime_t micros() override { return rec.micros(); }
    long pulseIn(uint32_t pin, uint32_t state, RadioLibTime_t timeout) override { return rec.pulseIn(pin, state, timeout); }
    void spiBegin() override {}
    void spiBeginTransaction() override {}
    void spiTransfer(uint8_t *out, size_t len, uint8_t *in) override { rec.spiTransfer(out, len, in); }
    void spiEndTransaction() override {}
    void spiEnd() override {}
    void yield() override {}
    uint32_t pinToInterrupt(uint32_t pin) override { return pin; }

  private:
    RecordingHal &rec;
};

static constexpr uint32_t LR20X0_TEST_IRQ_PIN = 7;

class TestLr2021Interface : public LR2021Interface
{
  public:
    explicit TestLr2021Interface(RecordingLockingHal *hal)
        : LR2021Interface(hal, 1, LR20X0_TEST_IRQ_PIN, RADIOLIB_NC, RADIOLIB_NC)
    {
    }

    using LR20x0Interface<LR2021>::applyRegulator;
    using LR20x0Interface<LR2021>::fastModemConfigLost;
    using LR20x0Interface<LR2021>::getPacketTime;
    using LR20x0Interface<LR2021>::isChannelActive;
    using LR20x0Interface<LR2021>::launchTransmit;
    using LR20x0Interface<LR2021>::startReceive;

    // The plain chip command: setStandbyXOSC() would also latch XOSC standby into the suite's shared driver.
    int16_t chipStandby(uint8_t mode) { return lora.standby(mode); }
    int16_t setCrc() { return lora.setCRC(2); }

    // init() would set the SF via begin(); RadioLib's default det_peak lookup needs one (see lr2021SetSf).
    void setSpreadingFactor(uint8_t sf) { TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, lora.setSpreadingFactor(sf)); }

    // begin() also tunes before it writes the SF, and that ordering is load-bearing: the SF write ends
    // in the DC-DC workaround's closing setFrequency(freqMHz), so without a frequency it fails with
    // INVALID_FREQUENCY (see lr2021Tune).
    void tune(RecordingHal &hal) { lr2021Tune(hal, lora); }
};

// One interface for the whole suite, never destroyed: the constructor registers a worker thread and
// sets RadioLibInterface::instance, and a failed assertion would skip a test-local destructor anyway.
// Each test gets the shared HAL reset, the chip modelled, and its IRQ line high so scanChannel()
// returns.
static TestLr2021Interface &lr20x0Interface(RecordingHal &hal)
{
    static RecordingLockingHal lockingHal(hal);
    // RadioInterface's constructor computes the slot time from myRegion, which nothing else here sets.
    static TestLr2021Interface *iface = [] {
        config.lora.region = meshtastic_Config_LoRaConfig_RegionCode_US;
        initRegion();
        return new TestLr2021Interface(&lockingHal);
    }();
    hal.reply(op16(RADIOLIB_LR2021_CMD_GET_PACKET_TYPE), 0x04, {0x04, RADIOLIB_LR2021_PACKET_TYPE_LORA}, 1);
    lr2021ModelCadExitCheck(hal);
    hal.irqPin = LR20X0_TEST_IRQ_PIN;
    iface->tune(hal);
    iface->setSpreadingFactor(9);
    hal.transactions.clear();
    return *iface;
}

// The exit byte the interface sends is one the chip takes, and the CAD it asks for actually starts.
static void test_lr20x0_isChannelActive_starts_a_cad_the_chip_accepts()
{
    RecordingHal &hal = freshHal();
    auto &iface = lr20x0Interface(hal);
    lr2021AnswerIrq(hal, RADIOLIB_LR2021_IRQ_CAD_DONE);
    (void)iface.isChannelActive();
    const auto &t = lr2021CadParams(hal);
    TEST_ASSERT_TRUE_MESSAGE(lr2021AcceptsLoraCadExit(t[4]), "SetLoraCadParams exit byte the LR2021 refuses (0x02 -> -706)");
    TEST_ASSERT_EQUAL_UINT32(1, hal.count(op16(RADIOLIB_LR2021_CMD_SET_LORA_CAD)));
    TEST_ASSERT_EQUAL_UINT32(0, hal.count(op16(RADIOLIB_LR2021_CMD_SET_CAD)));
}

// The bench failure as a test: a preamble on the air must read as busy, so the caller defers.
static void test_lr20x0_isChannelActive_reports_a_detected_preamble_busy()
{
    RecordingHal &hal = freshHal();
    auto &iface = lr20x0Interface(hal);
    lr2021AnswerIrq(hal, RADIOLIB_LR2021_IRQ_CAD_DETECTED | RADIOLIB_LR2021_IRQ_CAD_DONE);
    TEST_ASSERT_TRUE_MESSAGE(iface.isChannelActive(), "CAD detected a preamble, interface reported the channel free");
}

static void test_lr20x0_isChannelActive_reports_cad_done_free()
{
    RecordingHal &hal = freshHal();
    auto &iface = lr20x0Interface(hal);
    lr2021AnswerIrq(hal, RADIOLIB_LR2021_IRQ_CAD_DONE);
    TEST_ASSERT_FALSE(iface.isChannelActive());
}

// A SetTx the chip refuses must fail the launch, so startSend() takes its error path at once instead of
// waiting for a TX_DONE that never comes. Without paranoid SPI, only launchTransmit()'s status read finds it.
static void test_lr20x0_launchTransmit_reports_a_refused_settx()
{
    RecordingHal &hal = freshHal();
    auto &iface = lr20x0Interface(hal);
    hal.rejectUnless(op16(RADIOLIB_LR2021_CMD_SET_TX), [](const std::vector<uint8_t> &) { return false; }, 0x02);
    TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_SPI_CMD_INVALID, iface.launchTransmit(8));
    TEST_ASSERT_EQUAL_UINT32(1, hal.count(op16(RADIOLIB_LR2021_CMD_SET_TX)));
}

// develop's verdict on a failed scan: a CAD the chip refuses (-706) reads as a free channel, after one
// attempt. #12038 replaces this with ChannelScan::Failed; update this test there.
static void test_lr20x0_isChannelActive_reports_a_refused_cad_free()
{
    RecordingHal &hal = freshHal();
    auto &iface = lr20x0Interface(hal);
    hal.rejectUnless(
        op16(RADIOLIB_LR2021_CMD_SET_LORA_CAD), [](const std::vector<uint8_t> &) { return false; },
        RADIOLIB_LRXXXX_STAT_1_CMD_PERR);
    // A preamble on the air: if the refusal were ignored, the scan would report busy and fail this.
    lr2021AnswerIrq(hal, RADIOLIB_LR2021_IRQ_CAD_DETECTED | RADIOLIB_LR2021_IRQ_CAD_DONE);
    TEST_ASSERT_FALSE(iface.isChannelActive());
    TEST_ASSERT_EQUAL_UINT32(1, hal.count(op16(RADIOLIB_LR2021_CMD_SET_LORA_CAD)));
}

// The standby mode of the last SetStandby before the transaction being checked, which is transactions.back().
static uint8_t lr2021StandbyModeBeforeLast(const RecordingHal &hal)
{
    const auto &t = hal.transactions;
    const auto op = op16(RADIOLIB_LR2021_CMD_SET_STANDBY);
    for (size_t i = t.size() - 1; i-- > 0;)
        if (t[i].size() > 2 && std::equal(op.begin(), op.end(), t[i].begin()))
            return t[i][2];
    return 0xFF;
}

// The LR2021 takes SetRegMode only in STBY_RC (DS 6.3.18) and reports a refusal in the next command's status. init()
// moves a TCXO board to STBY_XOSC before it sets the regulator, so on a Mesh-Tracker X1 the refusal failed setCRC(2),
// init() returned false, and the node booted with no radio interface. applyRegulator() must leave STBY_XOSC first.
static void test_lr20x0_applyRegulator_sends_SetRegMode_from_standby_rc()
{
    RecordingHal &hal = freshHal();
    auto &iface = lr20x0Interface(hal);
    TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, iface.chipStandby(RADIOLIB_LR2021_STANDBY_XOSC)); // where init() leaves it
    static bool fromRc;
    fromRc = false;
    hal.rejectUnless(
        op16(RADIOLIB_LR2021_CMD_SET_REG_MODE),
        [&hal](const std::vector<uint8_t> &) { return fromRc = lr2021StandbyModeBeforeLast(hal) == RADIOLIB_LR2021_STANDBY_RC; },
        RADIOLIB_LRXXXX_STAT_1_CMD_FAIL);
    iface.applyRegulator();
    TEST_ASSERT_TRUE_MESSAGE(fromRc, "SetRegMode sent outside STBY_RC, which the LR2021 refuses");
    TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, iface.setCrc());
}

// applyRegulator() is warn-only, but a refusal lands on whatever command comes next. It must read the verdict itself,
// or a regulator the chip will not take fails the next step of init() instead.
static void test_lr20x0_applyRegulator_keeps_a_refused_SetRegMode_to_itself()
{
    RecordingHal &hal = freshHal();
    auto &iface = lr20x0Interface(hal);
    hal.rejectUnless(
        op16(RADIOLIB_LR2021_CMD_SET_REG_MODE), [](const std::vector<uint8_t> &) { return false; },
        RADIOLIB_LRXXXX_STAT_1_CMD_FAIL);
    iface.applyRegulator();
    TEST_ASSERT_EQUAL_UINT32(1, hal.count(op16(RADIOLIB_LR2021_CMD_SET_REG_MODE)));
    TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, iface.setCrc());
}

// Re-arming a running RX clears the FIFO between the standby that stops it and the SetRx that restarts it.
static void test_lr20x0_startReceive_clears_a_cut_off_frame_from_the_rx_fifo()
{
    RecordingHal &hal = freshHal();
    auto &iface = lr20x0Interface(hal);
    iface.startReceive();
    hal.transactions.clear();
    iface.startReceive();

    const auto lastIndexOf = [&hal](uint16_t opcode) {
        const std::vector<uint8_t> op = op16(opcode);
        int last = -1;
        for (size_t i = 0; i < hal.transactions.size(); i++) {
            const auto &t = hal.transactions[i];
            if (t.size() >= 2 && t[0] == op[0] && t[1] == op[1])
                last = (int)i;
        }
        return last;
    };
    const int standby = lastIndexOf(RADIOLIB_LR2021_CMD_SET_STANDBY);
    const int clear = lastIndexOf(RADIOLIB_LR2021_CMD_CLEAR_RX_FIFO);
    const int setRx = lastIndexOf(RADIOLIB_LR2021_CMD_SET_RX);
    TEST_ASSERT_GREATER_OR_EQUAL_INT_MESSAGE(0, standby, "no standby before the re-arm");
    TEST_ASSERT_GREATER_THAN_INT_MESSAGE(standby, clear, "RX FIFO not cleared after the standby");
    TEST_ASSERT_GREATER_THAN_INT_MESSAGE(clear, setRx, "RX FIFO cleared after RX was re-armed");
}

// The FLRC presets, run through reconfigure() against a chip that refuses a command meant for its other packet type, as
// the LR2021 does. Its own instance: these leave the driver and chip state of the shared one alone.
static TestLr2021Interface &lr2021FlrcInterface(RecordingHal &hal, Lr2021Model &chip)
{
    static RecordingLockingHal lockingHal(hal);
    static TestLr2021Interface *iface = [] {
        config.lora.region = meshtastic_Config_LoRaConfig_RegionCode_US;
        initRegion();
        return new TestLr2021Interface(&lockingHal);
    }();
    chip.attach(hal);
    hal.irqPin = LR20X0_TEST_IRQ_PIN; // the other pins then read low, BUSY among them
    return *iface;
}

static void lr2021UsePreset(TestLr2021Interface &iface, meshtastic_Config_LoRaConfig_RegionCode region,
                            meshtastic_Config_LoRaConfig_ModemPreset preset)
{
    config.lora.region = region;
    config.lora.use_preset = true;
    config.lora.modem_preset = preset;
    config.lora.tx_power = 10;
    initRegion();
    TEST_ASSERT_TRUE(iface.reconfigure());
    TEST_ASSERT_EQUAL_MESSAGE(preset, config.lora.modem_preset, "preset was replaced");
}

static void assertLr2021FlrcFrame(const RecordingHal &hal, const Lr2021Model &chip)
{
    TEST_ASSERT_EQUAL_UINT8(RADIOLIB_LR2021_PACKET_TYPE_FLRC, chip.packetType);
    TEST_ASSERT_FALSE_MESSAGE(chip.refused, "a command for the wrong packet type was sent");
    const auto *sync = hal.last(op16(RADIOLIB_LR2021_CMD_SET_FLRC_SYNCWORD));
    TEST_ASSERT_NOT_NULL(sync);
    TEST_ASSERT_TRUE(*sync == std::vector<uint8_t>({0x02, 0x4C, 1, 0x2D, 0x4B, 0xD4, 0x93}));
    // 32-bit preamble, 4-byte sync word; sent and matched as word 1, variable length, 3-byte CRC as the SX128x sends; 255 bytes,
    // not the 127 an SX128x stops at
    const auto *packet = hal.last(op16(RADIOLIB_LR2021_CMD_SET_FLRC_PACKET_PARAMS));
    TEST_ASSERT_NOT_NULL(packet);
    TEST_ASSERT_TRUE(*packet == std::vector<uint8_t>({0x02, 0x49, 0x1E, 0x4A, 0x00, 0xFF}));
}

// The modulation bytes are this chip's own codes for what test_sx128x_interface_sets_the_chip_up_for_each_fast_preset
// sends an SX1280; the two must stay the same on air.
static void test_lr20x0_sets_the_chip_up_for_each_flrc_preset()
{
    const struct {
        meshtastic_Config_LoRaConfig_ModemPreset preset;
        std::vector<uint8_t> modulation; // bit rate and bandwidth, coding rate and shaping
    } cases[] = {
        {meshtastic_Config_LoRaConfig_ModemPreset_FLRC_TURBO, {0x02, 0x48, 0x02, 0x25}},
        {meshtastic_Config_LoRaConfig_ModemPreset_FLRC_FAST, {0x02, 0x48, 0x02, 0x05}},
        {meshtastic_Config_LoRaConfig_ModemPreset_FLRC_MEDIUM, {0x02, 0x48, 0x04, 0x05}},
        {meshtastic_Config_LoRaConfig_ModemPreset_FLRC_LONG, {0x02, 0x48, 0x07, 0x05}},
    };
    const meshtastic_Config_LoRaConfig saved = config.lora;
    for (const auto &c : cases) {
        RecordingHal &hal = freshHal();
        static Lr2021Model chip;
        auto &iface = lr2021FlrcInterface(hal, chip);
        lr2021UsePreset(iface, meshtastic_Config_LoRaConfig_RegionCode_LORA_24, c.preset);
        const auto *modulation = hal.last(op16(RADIOLIB_LR2021_CMD_SET_FLRC_MODULATION_PARAMS));
        TEST_ASSERT_NOT_NULL(modulation);
        TEST_ASSERT_TRUE(*modulation == c.modulation);
        assertLr2021FlrcFrame(hal, chip);
        TEST_ASSERT_FALSE_MESSAGE(iface.fastModemConfigLost(), "a chip just set up must pass the lost-settings check");
        TEST_ASSERT_NOT_NULL(hal.last(op16(RADIOLIB_LR2021_CMD_SET_RX)));
    }
    config.lora = saved;
    initRegion();
}

// Out to FLRC and back must leave LoRa as it was, in the same band and across to sub-GHz.
static void test_lr20x0_goes_from_lora_to_flrc_and_back()
{
    const meshtastic_Config_LoRaConfig saved = config.lora;
    RecordingHal &hal = freshHal();
    static Lr2021Model chip;
    auto &iface = lr2021FlrcInterface(hal, chip);
    const auto LORA_24 = meshtastic_Config_LoRaConfig_RegionCode_LORA_24;
    // Twice, so that the second is the same-band path and its settings are the ones to come back to
    lr2021UsePreset(iface, LORA_24, meshtastic_Config_LoRaConfig_ModemPreset_LONG_FAST);
    lr2021UsePreset(iface, LORA_24, meshtastic_Config_LoRaConfig_ModemPreset_LONG_FAST);
    const uint16_t loraOps[] = {RADIOLIB_LR2021_CMD_SET_LORA_MODULATION_PARAMS, RADIOLIB_LR2021_CMD_SET_LORA_PACKET_PARAMS,
                                RADIOLIB_LR2021_CMD_SET_LORA_SYNCWORD};
    std::vector<std::vector<uint8_t>> before;
    for (uint16_t op : loraOps)
        before.push_back(*hal.last(op16(op)));

    lr2021UsePreset(iface, LORA_24, meshtastic_Config_LoRaConfig_ModemPreset_FLRC_FAST);
    assertLr2021FlrcFrame(hal, chip);

    hal.transactions.clear();
    lr2021UsePreset(iface, LORA_24, meshtastic_Config_LoRaConfig_ModemPreset_LONG_FAST);
    TEST_ASSERT_EQUAL_UINT8(RADIOLIB_LR2021_PACKET_TYPE_LORA, chip.packetType);
    for (size_t i = 0; i < before.size(); i++) {
        const auto *after = hal.last(op16(loraOps[i]));
        TEST_ASSERT_NOT_NULL(after);
        TEST_ASSERT_TRUE_MESSAGE(*after == before[i], "LoRa came back with other settings");
    }

    lr2021UsePreset(iface, LORA_24, meshtastic_Config_LoRaConfig_ModemPreset_FLRC_FAST);
    lr2021UsePreset(iface, meshtastic_Config_LoRaConfig_RegionCode_US, meshtastic_Config_LoRaConfig_ModemPreset_LONG_FAST);
    TEST_ASSERT_EQUAL_UINT8(RADIOLIB_LR2021_PACKET_TYPE_LORA, chip.packetType);
    TEST_ASSERT_FALSE_MESSAGE(chip.refused, "a command for the wrong packet type was sent");
    config.lora = saved;
    initRegion();
}

// A quiet channel is free, a strong signal is not, neither by a LoRa scan, and a chip that silently reset is set up
// again before anything is sent.
static void test_lr20x0_flrc_send_check_finds_a_reset_chip()
{
    const meshtastic_Config_LoRaConfig saved = config.lora;
    RecordingHal &hal = freshHal();
    static Lr2021Model chip;
    auto &iface = lr2021FlrcInterface(hal, chip);
    lr2021UsePreset(iface, meshtastic_Config_LoRaConfig_RegionCode_LORA_24, meshtastic_Config_LoRaConfig_ModemPreset_FLRC_FAST);
    TEST_ASSERT_FALSE(iface.isChannelActive());
    chip.rssiRaw = 50;
    TEST_ASSERT_TRUE(iface.isChannelActive());
    chip.rssiRaw = 120;
    TEST_ASSERT_EQUAL_UINT32(0, hal.count(op16(RADIOLIB_LR2021_CMD_SET_LORA_CAD)));

    chip.reset();
    TEST_ASSERT_TRUE(iface.fastModemConfigLost());
    hal.transactions.clear();
    TEST_ASSERT_TRUE_MESSAGE(iface.isChannelActive(), "a chip on its defaults was reported ready to send");
    assertLr2021FlrcFrame(hal, chip);
    TEST_ASSERT_FALSE(iface.isChannelActive());
    config.lora = saved;
    initRegion();
}

// Carrier sense listens in RX, but a send has to be set up from standby.
static void test_lr20x0_sends_from_standby()
{
    const meshtastic_Config_LoRaConfig saved = config.lora;
    for (auto preset : {meshtastic_Config_LoRaConfig_ModemPreset_FLRC_FAST, meshtastic_Config_LoRaConfig_ModemPreset_GFSK_FAST}) {
        RecordingHal &hal = freshHal();
        static Lr2021Model chip;
        auto &iface = lr2021FlrcInterface(hal, chip);
        lr2021UsePreset(iface, meshtastic_Config_LoRaConfig_RegionCode_LORA_24, preset);
        TEST_ASSERT_TRUE(chip.receiving);
        chip.commandsInRx = 0;
        TEST_ASSERT_FALSE(iface.isChannelActive());
        TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, iface.launchTransmit(20));
        TEST_ASSERT_EQUAL_INT(0, chip.commandsInRx);
        iface.startReceive();
    }
    config.lora = saved;
    initRegion();
}

// A packet over 127 bytes goes out whole, and the receiver is opened to full length again after it.
static void test_lr20x0_flrc_sends_a_packet_longer_than_an_sx128x_can()
{
    const meshtastic_Config_LoRaConfig saved = config.lora;
    RecordingHal &hal = freshHal();
    static Lr2021Model chip;
    auto &iface = lr2021FlrcInterface(hal, chip);
    lr2021UsePreset(iface, meshtastic_Config_LoRaConfig_RegionCode_LORA_24, meshtastic_Config_LoRaConfig_ModemPreset_FLRC_FAST);
    TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, iface.launchTransmit(200));
    TEST_ASSERT_EQUAL_UINT32(1, hal.count(op16(RADIOLIB_LR2021_CMD_SET_TX)));
    const auto *packet = hal.last(op16(RADIOLIB_LR2021_CMD_SET_FLRC_PACKET_PARAMS));
    TEST_ASSERT_TRUE(*packet == std::vector<uint8_t>({0x02, 0x49, 0x1E, 0x4A, 0x00, 200}));
    iface.startReceive();
    assertLr2021FlrcFrame(hal, chip);
    config.lora = saved;
    initRegion();
}

static void assertLr2021Sent(const RecordingHal &hal, uint16_t op, std::vector<uint8_t> args, const char *what)
{
    args.insert(args.begin(), {(uint8_t)(op >> 8), (uint8_t)op});
    const auto *sent = hal.last(op16(op));
    TEST_ASSERT_NOT_NULL_MESSAGE(sent, what);
    TEST_ASSERT_TRUE_MESSAGE(*sent == args, what);
}

// Sub-GHz the frame must be the SX126x's and at 2.4 GHz the SX128x's, or the chips cannot hear each other.
static void assertLr2021GfskFrame(const RecordingHal &hal, const Lr2021Model &chip, bool sx128x, uint8_t len = 255)
{
    TEST_ASSERT_EQUAL_UINT8(RADIOLIB_LR2021_PACKET_TYPE_GFSK, chip.packetType);
    TEST_ASSERT_FALSE_MESSAGE(chip.refused, "a command for the wrong packet type was sent");
    assertLr2021Sent(hal, RADIOLIB_LR2021_CMD_SET_GFSK_SYNCWORD, {0, 0, 0, 0, 0x2D, 0x4B, 0xD4, 0x93, 0x80 | 32}, "sync word");
    assertLr2021Sent(hal, RADIOLIB_LR2021_CMD_SET_GFSK_CRC_PARAMS, {0, 0, 0x10, 0x21, 0, 0, 0x1D, 0x0F}, "CRC");
    if (sx128x) { // 24-bit preamble, 16 to detect; 9-bit length; CRC not inverted, whitening on
        assertLr2021Sent(hal, RADIOLIB_LR2021_CMD_SET_GFSK_PACKET_PARAMS, {0, 24, 16, 2, 0, len, 0x21}, "packet");
        assertLr2021Sent(hal, RADIOLIB_LR2021_CMD_SET_GFSK_WHITENING_PARAMS, {0x10, 0x01}, "whitening");
    } else { // 32-bit preamble, 16 to detect; 8-bit length; CRC inverted, whitening on
        assertLr2021Sent(hal, RADIOLIB_LR2021_CMD_SET_GFSK_PACKET_PARAMS, {0, 32, 16, 1, 0, len, 0xA1}, "packet");
        assertLr2021Sent(hal, RADIOLIB_LR2021_CMD_SET_GFSK_WHITENING_PARAMS, {0x01, 0xFF}, "whitening");
    }
}

static void test_lr20x0_sets_the_chip_up_for_each_gfsk_preset()
{
    const auto EU = meshtastic_Config_LoRaConfig_RegionCode_EU_868;
    const auto LORA_24 = meshtastic_Config_LoRaConfig_RegionCode_LORA_24;
    const struct {
        meshtastic_Config_LoRaConfig_RegionCode region;
        meshtastic_Config_LoRaConfig_ModemPreset preset;
        uint32_t bitRate;
        uint8_t rxBw;
        uint32_t deviation;
        uint32_t msec; // airtime of 100 bytes: 888 bits sub-GHz, 881 at 2.4 GHz
    } cases[] = {
        {EU, meshtastic_Config_LoRaConfig_ModemPreset_GFSK_TURBO, 150000, RADIOLIB_LR2021_GFSK_OOK_RX_BW_238_1, 37500, 6},
        {EU, meshtastic_Config_LoRaConfig_ModemPreset_GFSK_FAST, 100000, RADIOLIB_LR2021_GFSK_OOK_RX_BW_238_1, 50000, 9},
        {EU, meshtastic_Config_LoRaConfig_ModemPreset_GFSK_MEDIUM, 50000, RADIOLIB_LR2021_GFSK_OOK_RX_BW_119_0, 25000, 18},
        {EU, meshtastic_Config_LoRaConfig_ModemPreset_GFSK_LONG, 25000, RADIOLIB_LR2021_GFSK_OOK_RX_BW_59_5, 12500, 36},
        {LORA_24, meshtastic_Config_LoRaConfig_ModemPreset_GFSK_TURBO, 2000000, RADIOLIB_LR2021_GFSK_OOK_RX_BW_2666, 500000, 1},
        {LORA_24, meshtastic_Config_LoRaConfig_ModemPreset_GFSK_FAST, 1000000, RADIOLIB_LR2021_GFSK_OOK_RX_BW_2222, 250000, 1},
        {LORA_24, meshtastic_Config_LoRaConfig_ModemPreset_GFSK_MEDIUM, 500000, RADIOLIB_LR2021_GFSK_OOK_RX_BW_769_2, 125000, 2},
        {LORA_24, meshtastic_Config_LoRaConfig_ModemPreset_GFSK_LONG, 250000, RADIOLIB_LR2021_GFSK_OOK_RX_BW_476_2, 62500, 4},
    };
    const meshtastic_Config_LoRaConfig saved = config.lora;
    for (const auto &c : cases) {
        RecordingHal &hal = freshHal();
        static Lr2021Model chip;
        auto &iface = lr2021FlrcInterface(hal, chip);
        lr2021UsePreset(iface, c.region, c.preset);
        assertLr2021Sent(hal, RADIOLIB_LR2021_CMD_SET_GFSK_MODULATION_PARAMS,
                         {(uint8_t)(c.bitRate >> 24), (uint8_t)(c.bitRate >> 16), (uint8_t)(c.bitRate >> 8), (uint8_t)c.bitRate,
                          RADIOLIB_LR2021_GFSK_BPSK_FLRC_OOK_SHAPING_GAUSS_BT_0_5, c.rxBw, (uint8_t)(c.deviation >> 16),
                          (uint8_t)(c.deviation >> 8), (uint8_t)c.deviation},
                         "modulation");
        assertLr2021GfskFrame(hal, chip, c.region == LORA_24);
        TEST_ASSERT_EQUAL_UINT32(c.msec, iface.getPacketTime(100, false));
        TEST_ASSERT_FALSE_MESSAGE(iface.fastModemConfigLost(), "a chip just set up must pass the lost-settings check");
        TEST_ASSERT_NOT_NULL(hal.last(op16(RADIOLIB_LR2021_CMD_SET_RX)));
    }
    config.lora = saved;
    initRegion();
}

// RadioLib writes its own frame again for each send and each return to RX, so ours must go in after it, before the start.
static void test_lr20x0_gfsk_keeps_its_frame_through_a_send()
{
    const meshtastic_Config_LoRaConfig saved = config.lora;
    for (bool sx128x : {false, true}) {
        RecordingHal &hal = freshHal();
        static Lr2021Model chip;
        auto &iface = lr2021FlrcInterface(hal, chip);
        lr2021UsePreset(iface,
                        sx128x ? meshtastic_Config_LoRaConfig_RegionCode_LORA_24 : meshtastic_Config_LoRaConfig_RegionCode_EU_868,
                        meshtastic_Config_LoRaConfig_ModemPreset_GFSK_FAST);
        for (bool tx : {true, false}) {
            hal.transactions.clear();
            if (tx)
                TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, iface.launchTransmit(200));
            else
                iface.startReceive();
            const uint16_t start = tx ? RADIOLIB_LR2021_CMD_SET_TX : RADIOLIB_LR2021_CMD_SET_RX;
            int packetAt = -1, startAt = -1;
            for (size_t i = 0; i < hal.transactions.size(); i++) {
                const auto &t = hal.transactions[i];
                const uint16_t op = t.size() >= 2 ? (t[0] << 8) | t[1] : 0;
                if (op == RADIOLIB_LR2021_CMD_SET_GFSK_PACKET_PARAMS)
                    packetAt = i;
                else if (op == start)
                    startAt = i;
            }
            TEST_ASSERT_GREATER_THAN_INT_MESSAGE(packetAt, startAt, "frame set after the radio started");
            const auto *sent = hal.last(op16(RADIOLIB_LR2021_CMD_SET_GFSK_PACKET_PARAMS));
            const uint8_t len = tx ? 200 : 255;
            const auto expected = sx128x ? std::vector<uint8_t>{0x02, 0x41, 0, 24, 16, 2, 0, len, 0x21}
                                         : std::vector<uint8_t>{0x02, 0x41, 0, 32, 16, 1, 0, len, 0xA1};
            TEST_ASSERT_TRUE(*sent == expected);
        }
    }
    config.lora = saved;
    initRegion();
}

// Every way in and out of GFSK, ending in LoRa with no command refused; and a silently reset chip is set up again.
static void test_lr20x0_goes_between_gfsk_flrc_and_lora()
{
    const meshtastic_Config_LoRaConfig saved = config.lora;
    RecordingHal &hal = freshHal();
    static Lr2021Model chip;
    auto &iface = lr2021FlrcInterface(hal, chip);
    const auto EU = meshtastic_Config_LoRaConfig_RegionCode_EU_868;
    const auto LORA_24 = meshtastic_Config_LoRaConfig_RegionCode_LORA_24;

    lr2021UsePreset(iface, EU, meshtastic_Config_LoRaConfig_ModemPreset_LONG_FAST);
    lr2021UsePreset(iface, EU, meshtastic_Config_LoRaConfig_ModemPreset_GFSK_FAST);
    assertLr2021GfskFrame(hal, chip, false);
    lr2021UsePreset(iface, LORA_24, meshtastic_Config_LoRaConfig_ModemPreset_GFSK_FAST);
    assertLr2021GfskFrame(hal, chip, true);
    lr2021UsePreset(iface, LORA_24, meshtastic_Config_LoRaConfig_ModemPreset_FLRC_FAST);
    assertLr2021FlrcFrame(hal, chip);
    lr2021UsePreset(iface, LORA_24, meshtastic_Config_LoRaConfig_ModemPreset_GFSK_LONG);
    assertLr2021GfskFrame(hal, chip, true);

    chip.reset();
    TEST_ASSERT_TRUE(iface.fastModemConfigLost());
    Time::setTestMillis(Time::getMillis() + 31 * 1000); // recovery runs once per 30 s, and the FLRC test has just used it
    const bool held = iface.isChannelActive();
    Time::useRealClock();
    TEST_ASSERT_TRUE_MESSAGE(held, "a chip on its defaults was reported ready to send");
    assertLr2021GfskFrame(hal, chip, true);

    hal.transactions.clear();
    lr2021UsePreset(iface, EU, meshtastic_Config_LoRaConfig_ModemPreset_LONG_FAST);
    TEST_ASSERT_EQUAL_UINT8(RADIOLIB_LR2021_PACKET_TYPE_LORA, chip.packetType);
    TEST_ASSERT_FALSE_MESSAGE(chip.refused, "a command for the wrong packet type was sent");
    TEST_ASSERT_EQUAL_UINT32(0, hal.count(op16(RADIOLIB_LR2021_CMD_SET_GFSK_PACKET_PARAMS)));
    config.lora = saved;
    initRegion();
}

// Should a reset chip come up in the packet type the preset wants, its reset source is all that gives it away.
static void test_lr20x0_finds_a_reset_that_lands_in_gfsk()
{
    const meshtastic_Config_LoRaConfig saved = config.lora;
    RecordingHal &hal = freshHal();
    static Lr2021Model chip;
    auto &iface = lr2021FlrcInterface(hal, chip);
    lr2021UsePreset(iface, meshtastic_Config_LoRaConfig_RegionCode_EU_868, meshtastic_Config_LoRaConfig_ModemPreset_GFSK_FAST);
    TEST_ASSERT_FALSE(iface.fastModemConfigLost());
    chip.reset(RADIOLIB_LR2021_PACKET_TYPE_GFSK);
    TEST_ASSERT_TRUE(iface.fastModemConfigLost());
    config.lora = saved;
    initRegion();
}

// A setup that stops part-way is in the right packet type with settings missing: nothing is sent until it is done again.
static void test_lr20x0_finishes_a_gfsk_setup_that_failed()
{
    const meshtastic_Config_LoRaConfig saved = config.lora;
    RecordingHal &hal = freshHal();
    static Lr2021Model chip;
    auto &iface = lr2021FlrcInterface(hal, chip);
    const auto EU = meshtastic_Config_LoRaConfig_RegionCode_EU_868;
    lr2021UsePreset(iface, EU, meshtastic_Config_LoRaConfig_ModemPreset_LONG_FAST);

    chip.refuse = [](const uint8_t *out, size_t len) {
        return len > 2 && ((out[0] << 8) | out[1]) == RADIOLIB_LR2021_CMD_SET_GFSK_WHITENING_PARAMS;
    };
    config.lora.modem_preset = meshtastic_Config_LoRaConfig_ModemPreset_GFSK_FAST;
    TEST_ASSERT_FALSE(iface.reconfigure());
    chip.refuse = nullptr;
    TEST_ASSERT_EQUAL_UINT8(RADIOLIB_LR2021_PACKET_TYPE_GFSK, chip.packetType);
    TEST_ASSERT_TRUE(iface.fastModemConfigLost());

    Time::setTestMillis(Time::getMillis() + 120 * 1000); // clear of the recoveries the other tests here have used
    const bool held = iface.isChannelActive();
    Time::useRealClock();
    TEST_ASSERT_TRUE_MESSAGE(held, "a half set up chip was reported ready to send");
    assertLr2021GfskFrame(hal, chip, false);
    TEST_ASSERT_FALSE(iface.fastModemConfigLost());
    config.lora = saved;
    initRegion();
}

// The chip reports a refusal on the next transfer, which must not be the one that puts it on the air.
static void test_lr20x0_does_not_send_when_the_gfsk_frame_is_refused()
{
    const meshtastic_Config_LoRaConfig saved = config.lora;
    RecordingHal &hal = freshHal();
    static Lr2021Model chip;
    auto &iface = lr2021FlrcInterface(hal, chip);
    lr2021UsePreset(iface, meshtastic_Config_LoRaConfig_RegionCode_EU_868, meshtastic_Config_LoRaConfig_ModemPreset_GFSK_FAST);
    hal.transactions.clear();
    unsigned refusals = 0;
    chip.refuse = [&refusals](const uint8_t *out, size_t len) { // ours only: RadioLib's own asks for 32 bits to detect
        const bool ours = len > 4 && ((out[0] << 8) | out[1]) == RADIOLIB_LR2021_CMD_SET_GFSK_PACKET_PARAMS && out[4] == 16;
        refusals += ours;
        return ours;
    };
    const int16_t res = iface.launchTransmit(50);
    chip.refuse = nullptr;
    TEST_ASSERT_EQUAL_UINT32(1, refusals);
    TEST_ASSERT_NOT_EQUAL_INT16(RADIOLIB_ERR_NONE, res);
    TEST_ASSERT_EQUAL_UINT32(0, hal.count(op16(RADIOLIB_LR2021_CMD_SET_TX)));
    config.lora = saved;
    initRegion();
}

// SyncFail stays set until RX starts again. Counted as a frame on its way, it would stop the noise floor readings.
static void test_lr20x0_a_failed_sync_word_is_not_a_pending_frame()
{
    RecordingHal &hal = freshHal();
    static Lr2021Model chip;
    auto &iface = lr2021FlrcInterface(hal, chip);
    chip.irq = RADIOLIB_LR2021_IRQ_SYNC_FAIL;
    TEST_ASSERT_FALSE(iface.isIRQPending());
    chip.irq |= RADIOLIB_LR2021_IRQ_RX_DONE;
    TEST_ASSERT_TRUE(iface.isIRQPending());
}

// Noise sets off a 16-bit preamble detector, so outside LoRa the flag says nothing about a frame.
static void test_lr20x0_a_preamble_is_a_pending_frame_in_lora_only()
{
    const meshtastic_Config_LoRaConfig saved = config.lora;
    RecordingHal &hal = freshHal();
    static Lr2021Model chip;
    auto &iface = lr2021FlrcInterface(hal, chip);
    const auto LORA_24 = meshtastic_Config_LoRaConfig_RegionCode_LORA_24;
    for (auto preset : {meshtastic_Config_LoRaConfig_ModemPreset_LONG_FAST, meshtastic_Config_LoRaConfig_ModemPreset_FLRC_FAST,
                        meshtastic_Config_LoRaConfig_ModemPreset_GFSK_FAST}) {
        lr2021UsePreset(iface, LORA_24, preset);
        chip.irq = RADIOLIB_LR2021_IRQ_PREAMBLE_DETECTED;
        TEST_ASSERT_EQUAL(preset == meshtastic_Config_LoRaConfig_ModemPreset_LONG_FAST, iface.isIRQPending());
        chip.irq = 0;
    }
    config.lora = saved;
    initRegion();
}

// GFSK in both bands; FLRC only at 2.4 GHz, as the presets are not defined below it.
static void test_lr20x0_runs_gfsk_in_both_bands_and_flrc_in_one()
{
    RecordingHal &hal = freshHal();
    static Lr2021Model chip;
    auto &iface = lr2021FlrcInterface(hal, chip);
    const auto LORA_24 = meshtastic_Config_LoRaConfig_RegionCode_LORA_24;
    TEST_ASSERT_TRUE(iface.canRunPreset(LORA_24, meshtastic_Config_LoRaConfig_ModemPreset_FLRC_LONG));
    TEST_ASSERT_TRUE(iface.canRunPreset(LORA_24, meshtastic_Config_LoRaConfig_ModemPreset_GFSK_LONG));
    TEST_ASSERT_TRUE(
        iface.canRunPreset(meshtastic_Config_LoRaConfig_RegionCode_EU_868, meshtastic_Config_LoRaConfig_ModemPreset_GFSK_LONG));
    TEST_ASSERT_FALSE(
        iface.canRunPreset(meshtastic_Config_LoRaConfig_RegionCode_EU_868, meshtastic_Config_LoRaConfig_ModemPreset_FLRC_LONG));
}

static void runLr20x0InterfaceTests()
{
    RUN_TEST(test_lr20x0_isChannelActive_starts_a_cad_the_chip_accepts);
    RUN_TEST(test_lr20x0_isChannelActive_reports_a_detected_preamble_busy);
    RUN_TEST(test_lr20x0_isChannelActive_reports_cad_done_free);
    RUN_TEST(test_lr20x0_launchTransmit_reports_a_refused_settx);
    RUN_TEST(test_lr20x0_isChannelActive_reports_a_refused_cad_free);
    RUN_TEST(test_lr20x0_applyRegulator_sends_SetRegMode_from_standby_rc);
    RUN_TEST(test_lr20x0_applyRegulator_keeps_a_refused_SetRegMode_to_itself);
    RUN_TEST(test_lr20x0_startReceive_clears_a_cut_off_frame_from_the_rx_fifo);
    RUN_TEST(test_lr20x0_sets_the_chip_up_for_each_flrc_preset);
    RUN_TEST(test_lr20x0_goes_from_lora_to_flrc_and_back);
    RUN_TEST(test_lr20x0_flrc_send_check_finds_a_reset_chip);
    RUN_TEST(test_lr20x0_flrc_sends_a_packet_longer_than_an_sx128x_can);
    RUN_TEST(test_lr20x0_sets_the_chip_up_for_each_gfsk_preset);
    RUN_TEST(test_lr20x0_sends_from_standby);
    RUN_TEST(test_lr20x0_gfsk_keeps_its_frame_through_a_send);
    RUN_TEST(test_lr20x0_goes_between_gfsk_flrc_and_lora);
    RUN_TEST(test_lr20x0_finds_a_reset_that_lands_in_gfsk);
    RUN_TEST(test_lr20x0_finishes_a_gfsk_setup_that_failed);
    RUN_TEST(test_lr20x0_does_not_send_when_the_gfsk_frame_is_refused);
    RUN_TEST(test_lr20x0_a_failed_sync_word_is_not_a_pending_frame);
    RUN_TEST(test_lr20x0_a_preamble_is_a_pending_frame_in_lora_only);
    RUN_TEST(test_lr20x0_runs_gfsk_in_both_bands_and_flrc_in_one);
}
