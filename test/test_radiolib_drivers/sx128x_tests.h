#pragma once

// SX128x (SX1280): the calls SX128xInterface makes, minus begin().

#include "RecordingHal.h"
#include "Sx12xxModel.h"
#include "TestUtil.h"
#include "lr20x0_interface_tests.h" // RecordingLockingHal
#include "mesh/SX1280Interface.h"

// SX128x sets its SPI framing in begin() (modSetup()), not its constructor, and begin() cannot run
// without a chip. This is the same framing, as of RadioLib 7.8.0, minus the status parser: it is
// private in SX128x, and the HAL never answers with an error status anyway.
static void sx128xFraming(Module &mod)
{
    mod.spiConfig.widths[RADIOLIB_MODULE_SPI_WIDTH_ADDR] = Module::BITS_16;
    mod.spiConfig.widths[RADIOLIB_MODULE_SPI_WIDTH_CMD] = Module::BITS_8;
    mod.spiConfig.widths[RADIOLIB_MODULE_SPI_WIDTH_STATUS] = Module::BITS_8;
    mod.spiConfig.statusPos = 0;
    mod.spiConfig.cmds[RADIOLIB_MODULE_SPI_COMMAND_READ] = RADIOLIB_SX128X_CMD_READ_REGISTER;
    mod.spiConfig.cmds[RADIOLIB_MODULE_SPI_COMMAND_WRITE] = RADIOLIB_SX128X_CMD_WRITE_REGISTER;
    mod.spiConfig.cmds[RADIOLIB_MODULE_SPI_COMMAND_NOP] = RADIOLIB_SX128X_CMD_NOP;
    mod.spiConfig.cmds[RADIOLIB_MODULE_SPI_COMMAND_STATUS] = RADIOLIB_SX128X_CMD_GET_STATUS;
    mod.spiConfig.stream = true;
    mod.spiConfig.parseStatusCb = nullptr;
}

// The LoRa setters ask for the packet type first. 0x01 is LoRa and matches no SX128x error code.
#define SX128X_RADIO(hal)                                                                                                        \
    RecordingHal &hal = freshHal();                                                                                              \
    hal.reply({RADIOLIB_SX128X_CMD_GET_PACKET_TYPE}, RADIOLIB_SX128X_PACKET_TYPE_LORA);                                          \
    Module mod(&hal, 1, RADIOLIB_NC, RADIOLIB_NC, 2);                                                                            \
    SX1280 radio(&mod);                                                                                                          \
    sx128xFraming(mod)

static void test_sx128x_setFrequency_sends_rf_frequency()
{
    SX128X_RADIO(hal);
    TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, radio.setFrequency(2440.0));
    const auto *t = hal.first({RADIOLIB_SX128X_CMD_SET_RF_FREQUENCY});
    TEST_ASSERT_NOT_NULL(t);
    TEST_ASSERT_EQUAL_UINT32(4, t->size()); // opcode + 24-bit frf
}

static void test_sx128x_lora_modulation_setters_send_modulation_params()
{
    SX128X_RADIO(hal);
    TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, radio.setSpreadingFactor(9));
    TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, radio.setBandwidth(812.5));
    TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, radio.setCodingRate(5, true));
    TEST_ASSERT_EQUAL_UINT32(3, hal.count({RADIOLIB_SX128X_CMD_SET_MODULATION_PARAMS}));
}

// SX128xInterface passes cr != 7 as the long-interleave flag: 4/7 has no long-interleaver code.
static void test_sx128x_coding_rate_long_interleaves_except_4_7()
{
    SX128X_RADIO(hal);
    TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, radio.setCodingRate(5, true));
    const auto *t = hal.last({RADIOLIB_SX128X_CMD_SET_MODULATION_PARAMS});
    TEST_ASSERT_NOT_NULL(t);
    TEST_ASSERT_EQUAL_UINT32(4, t->size()); // opcode + sf, bw, cr
    TEST_ASSERT_EQUAL_UINT8(5, (*t)[3]);    // 4/5, long interleaver
    TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, radio.setCodingRate(7, false));
    t = hal.last({RADIOLIB_SX128X_CMD_SET_MODULATION_PARAMS});
    TEST_ASSERT_NOT_NULL(t);
    TEST_ASSERT_EQUAL_UINT8(3, (*t)[3]); // 4/7, short interleaver
}

static void test_sx128x_packet_setters_send_packet_params()
{
    SX128X_RADIO(hal);
    TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, radio.setPreambleLength(16));
    TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, radio.setCRC(2));
    TEST_ASSERT_EQUAL_UINT32(2, hal.count({RADIOLIB_SX128X_CMD_SET_PACKET_PARAMS}));
}

static void test_sx128x_other_setters_and_modes_succeed()
{
    SX128X_RADIO(hal);
    TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, radio.setSyncWord(0x12));
    TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, radio.setOutputPower(10));
    TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, radio.standby());
    TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, radio.startReceive());
    TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, radio.sleep());
    TEST_ASSERT_EQUAL_UINT32(1, hal.count({RADIOLIB_SX128X_CMD_SET_TX_PARAMS}));
    TEST_ASSERT_EQUAL_UINT32(1, hal.count({RADIOLIB_SX128X_CMD_SET_RX}));
}

// The SX128x status is the first byte of every exchange, not the second (jgromes/RadioLib#1872). These run begin(), the call
// SX128xInterface::init() makes, so they see RadioLib's own framing rather than sx128xFraming()'s copy. begin() first reads the
// version string: opcode, address(2) and a status byte, then the string.
#define SX128X_BEGIN_RADIO(hal)                                                                                                  \
    RecordingHal &hal = freshHal();                                                                                              \
    hal.reply({RADIOLIB_SX128X_CMD_GET_PACKET_TYPE}, RADIOLIB_SX128X_PACKET_TYPE_LORA);                                          \
    hal.reply(                                                                                                                   \
        {RADIOLIB_SX128X_CMD_READ_REGISTER, RADIOLIB_SX128X_REG_VERSION_STRING >> 8, RADIOLIB_SX128X_REG_VERSION_STRING & 0xFF}, \
        0x00, {0x04, 0x04, 0x04, 0x04, 'S', 'X', '1', '2', '8', '0'});                                                           \
    Module mod(&hal, 1, RADIOLIB_NC, RADIOLIB_NC, 2);                                                                            \
    SX1280 radio(&mod)

static int16_t sx128xBegin(SX1280 &radio)
{
    return radio.begin(2440.0, 812.5, 9, 7, 0x12, 10, 16);
}

// The framing begin() leaves is the one the setter tests above assume.
static void test_sx128x_begin_reads_status_from_the_first_byte()
{
    SX128X_BEGIN_RADIO(hal);
    TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, sx128xBegin(radio));
    TEST_ASSERT_EQUAL_UINT8(0, mod.spiConfig.statusPos);
    TEST_ASSERT_EQUAL(Module::BITS_8, mod.spiConfig.widths[RADIOLIB_MODULE_SPI_WIDTH_STATUS]);
    TEST_ASSERT_NOT_NULL(mod.spiConfig.parseStatusCb);
}

// A command the chip refuses, reported in the first byte, fails begin() and so the interface's init().
static void test_sx128x_status_error_in_first_byte_fails_begin()
{
    SX128X_BEGIN_RADIO(hal);
    hal.reply({RADIOLIB_SX128X_CMD_SET_REGULATOR_MODE}, 0x04, {RADIOLIB_SX128X_STATUS_CMD_ERROR});
    TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_SPI_CMD_INVALID, sx128xBegin(radio));
}

class TestSx1280Interface : public SX1280Interface
{
  public:
    explicit TestSx1280Interface(RecordingLockingHal *hal) : SX1280Interface(hal, 1, RADIOLIB_NC, RADIOLIB_NC, RADIOLIB_NC)
    {
        sx128xFraming(module);
    }
    using SX128xInterface<SX1280>::fastModemConfigLost;
    using SX128xInterface<SX1280>::isChannelActive;
    using SX128xInterface<SX1280>::startReceive;
    int16_t chipTransmit(uint8_t *data, size_t len) { return lora.startTransmit(data, len); }
    int16_t setSyncWord(uint8_t *word, size_t len) { return lora.setSyncWord(word, len); }
};

// Never destroyed, for the reasons given at lr20x0Interface().
static TestSx1280Interface &sx1280Interface(RecordingHal &hal)
{
    static RecordingLockingHal lockingHal(hal);
    static TestSx1280Interface *iface = [] {
        config.lora.region = meshtastic_Config_LoRaConfig_RegionCode_US;
        initRegion();
        return new TestSx1280Interface(&lockingHal);
    }();
    return *iface;
}

// SX128xInterface's own chip setup in src/mesh/SX128xInterface.cpp, run against a chip that remembers what it is told:
// reconfigure() on each FLRC and GFSK preset, and back to LoRa. A wrong value here is a radio that hears nobody.
static Sx12xxModel &sx128xModel(RecordingHal &hal)
{
    static Sx12xxModel model({RADIOLIB_SX128X_CMD_GET_PACKET_TYPE, RADIOLIB_SX128X_CMD_READ_REGISTER,
                              RADIOLIB_SX128X_CMD_WRITE_REGISTER, RADIOLIB_SX128X_CMD_GET_RSSI_INST,
                              RADIOLIB_SX128X_CMD_GET_IRQ_STATUS, RADIOLIB_SX128X_REG_VERSION_STRING, "SX1280 V3B 1234"});
    model.attach(hal);
    return model;
}

static void sx128xUsePreset(TestSx1280Interface &iface, meshtastic_Config_LoRaConfig_ModemPreset preset)
{
    config.lora.region = meshtastic_Config_LoRaConfig_RegionCode_LORA_24;
    config.lora.use_preset = true;
    config.lora.modem_preset = preset;
    config.lora.tx_power = 10;
    initRegion();
    TEST_ASSERT_TRUE(iface.reconfigure());
    TEST_ASSERT_EQUAL_MESSAGE(preset, config.lora.modem_preset, "preset was replaced");
}

static void assertSx128xFastFrame(const RecordingHal &hal, Sx12xxModel &chip, bool flrc)
{
    TEST_ASSERT_EQUAL_UINT8(flrc ? RADIOLIB_SX128X_PACKET_TYPE_FLRC : RADIOLIB_SX128X_PACKET_TYPE_GFSK, chip.packetType);
    TEST_ASSERT_TRUE(chip.read(RADIOLIB_SX128X_REG_SYNC_WORD_1_BYTE_3, 4) == std::vector<uint8_t>({0x2D, 0x4B, 0xD4, 0x93}));
    // Preamble (32 bits, GFSK 24), 4-byte sync word, match word 1, variable length, longest frame, 2-byte CRC, whitening.
    // The chip takes 127 bytes at most in FLRC, and setCRC() leaves 255 there, so the length is the one to watch.
    assertLastSent(hal, {RADIOLIB_SX128X_CMD_SET_PACKET_PARAMS, uint8_t(flrc ? 0x70 : 0x50), uint8_t(flrc ? 0x04 : 0x06),
                         RADIOLIB_SX128X_GFSK_FLRC_SYNC_WORD_1, RADIOLIB_SX128X_GFSK_FLRC_PACKET_VARIABLE,
                         uint8_t(flrc ? 127 : 255), RADIOLIB_SX128X_GFSK_FLRC_CRC_2_BYTE,
                         uint8_t(flrc ? RADIOLIB_SX128X_GFSK_BLE_WHITENING_OFF : RADIOLIB_SX128X_GFSK_BLE_WHITENING_ON)});
    // Flags on: RX done, sync word, header, header error, CRC error, timeout, and not the preamble, which noise sets off.
    // On the interrupt pin: RX done.
    assertLastSent(hal, {RADIOLIB_SX128X_CMD_SET_DIO_IRQ_PARAMS, 0x40, 0x76, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00});
}

static void test_sx128x_interface_sets_the_chip_up_for_each_fast_preset()
{
    const struct {
        meshtastic_Config_LoRaConfig_ModemPreset preset;
        bool flrc;
        std::vector<uint8_t> modulation; // bit rate and bandwidth, coding rate or modulation index, shaping
    } cases[] = {
        {meshtastic_Config_LoRaConfig_ModemPreset_FLRC_TURBO, true, {0x8B, 0x45, 0x04, 0x20}},
        {meshtastic_Config_LoRaConfig_ModemPreset_FLRC_FAST, true, {0x8B, 0x45, 0x00, 0x20}},
        {meshtastic_Config_LoRaConfig_ModemPreset_FLRC_MEDIUM, true, {0x8B, 0x86, 0x00, 0x20}},
        {meshtastic_Config_LoRaConfig_ModemPreset_FLRC_LONG, true, {0x8B, 0xEB, 0x00, 0x20}},
        {meshtastic_Config_LoRaConfig_ModemPreset_GFSK_TURBO, false, {0x8B, 0x04, 0x01, 0x20}},
        {meshtastic_Config_LoRaConfig_ModemPreset_GFSK_FAST, false, {0x8B, 0x4C, 0x01, 0x20}},
        {meshtastic_Config_LoRaConfig_ModemPreset_GFSK_MEDIUM, false, {0x8B, 0x8D, 0x01, 0x20}},
        {meshtastic_Config_LoRaConfig_ModemPreset_GFSK_LONG, false, {0x8B, 0xCE, 0x01, 0x20}},
    };
    const meshtastic_Config_LoRaConfig saved = config.lora;
    for (const auto &c : cases) {
        RecordingHal &hal = freshHal();
        auto &iface = sx1280Interface(hal);
        auto &chip = sx128xModel(hal);
        sx128xUsePreset(iface, c.preset);
        assertLastSent(hal, c.modulation);
        assertSx128xFastFrame(hal, chip, c.flrc);
        TEST_ASSERT_FALSE_MESSAGE(iface.fastModemConfigLost(), "a chip just set up must pass the lost-settings check");
        TEST_ASSERT_NOT_NULL(hal.last({RADIOLIB_SX128X_CMD_SET_RX}));
    }
    config.lora = saved;
    initRegion();
}

static void test_sx128x_interface_goes_from_lora_to_flrc_gfsk_and_back()
{
    const meshtastic_Config_LoRaConfig saved = config.lora;
    RecordingHal &hal = freshHal();
    auto &iface = sx1280Interface(hal);
    auto &chip = sx128xModel(hal);
    sx128xUsePreset(iface, meshtastic_Config_LoRaConfig_ModemPreset_LONG_FAST);
    TEST_ASSERT_EQUAL_UINT8(RADIOLIB_SX128X_PACKET_TYPE_LORA, chip.packetType);
    const auto loraSync = chip.read(RADIOLIB_SX128X_REG_LORA_SYNC_WORD_MSB, 2);
    const std::vector<uint8_t> loraModulation = *hal.last({RADIOLIB_SX128X_CMD_SET_MODULATION_PARAMS});
    const std::vector<uint8_t> loraPacket = *hal.last({RADIOLIB_SX128X_CMD_SET_PACKET_PARAMS});

    sx128xUsePreset(iface, meshtastic_Config_LoRaConfig_ModemPreset_FLRC_FAST);
    assertSx128xFastFrame(hal, chip, true);
    sx128xUsePreset(iface, meshtastic_Config_LoRaConfig_ModemPreset_GFSK_FAST);
    assertSx128xFastFrame(hal, chip, false);

    sx128xUsePreset(iface, meshtastic_Config_LoRaConfig_ModemPreset_LONG_FAST);
    TEST_ASSERT_EQUAL_UINT8(RADIOLIB_SX128X_PACKET_TYPE_LORA, chip.packetType);
    TEST_ASSERT_TRUE(loraSync == chip.read(RADIOLIB_SX128X_REG_LORA_SYNC_WORD_MSB, 2));
    assertLastSent(hal, loraModulation);
    assertLastSent(hal, loraPacket);
    config.lora = saved;
    initRegion();
}

// The send check, real driver and real caller: a quiet channel is free, a strong signal is not, and a chip that silently
// reset is set up again, its frame length limit included, before anything is sent on its defaults.
static void test_sx128x_interface_flrc_send_check_finds_a_reset_chip()
{
    const meshtastic_Config_LoRaConfig saved = config.lora;
    RecordingHal &hal = freshHal();
    auto &iface = sx1280Interface(hal);
    auto &chip = sx128xModel(hal);
    sx128xUsePreset(iface, meshtastic_Config_LoRaConfig_ModemPreset_FLRC_FAST);
    TEST_ASSERT_FALSE(iface.isChannelActive());
    TEST_ASSERT_EQUAL_UINT32(0, hal.count({RADIOLIB_SX128X_CMD_SET_CAD})); // LoRa only
    chip.rssiRaw = 100;                                                    // -50 dBm
    TEST_ASSERT_TRUE(iface.isChannelActive());
    chip.rssiRaw = 240;

    chip.reset();
    TEST_ASSERT_TRUE(iface.fastModemConfigLost());
    hal.transactions.clear();
    TEST_ASSERT_TRUE_MESSAGE(iface.isChannelActive(), "a chip on its defaults was reported ready to send");
    assertSx128xFastFrame(hal, chip, true);
    TEST_ASSERT_FALSE(iface.isChannelActive());
    config.lora = saved;
    initRegion();
}

// The check must read where RadioLib wrote the word, and tell it from any other content or a dead data line.
static void test_sx128x_fastModemConfigLost_reads_the_sync_word_back()
{
    const struct {
        std::vector<uint8_t> sync;
        bool lost;
    } cases[] = {{{0x2D, 0x4B, 0xD4, 0x93}, false},
                 {{0x2D, 0x4B, 0xD4, 0x92}, true},
                 {{0x00, 0x00, 0x00, 0x00}, true},
                 {{0xFF, 0xFF, 0xFF, 0xFF}, true}};
    const meshtastic_Config_LoRaConfig saved = config.lora;
    {
        RecordingHal &hal = freshHal();
        auto &iface = sx1280Interface(hal);
        sx128xModel(hal);
        sx128xUsePreset(iface, meshtastic_Config_LoRaConfig_ModemPreset_FLRC_FAST); // without a finished setup it is always lost
    }
    for (const auto &c : cases) {
        RecordingHal &hal = freshHal();
        auto &iface = sx1280Interface(hal);
        hal.reply({RADIOLIB_SX128X_CMD_GET_PACKET_TYPE}, RADIOLIB_SX128X_PACKET_TYPE_FLRC);
        uint8_t word[] = {0x2D, 0x4B, 0xD4, 0x93};
        TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, iface.setSyncWord(word, sizeof(word)));
        const auto *write = hal.first({RADIOLIB_SX128X_CMD_WRITE_REGISTER});
        TEST_ASSERT_NOT_NULL(write);

        std::vector<uint8_t> answer = {0x04, 0x04, 0x04, 0x04}; // opcode, address, status
        answer.insert(answer.end(), c.sync.begin(), c.sync.end());
        hal.reply({RADIOLIB_SX128X_CMD_READ_REGISTER, (*write)[1], (*write)[2]}, 0x04, answer);
        hal.transactions.clear();
        TEST_ASSERT_EQUAL(c.lost, iface.fastModemConfigLost());
        TEST_ASSERT_EQUAL_UINT32(c.lost ? 2 : 1, hal.transactions.size()); // a bad read is repeated before it counts
    }
    config.lora = saved;
    initRegion();
}

// The sync word goes in before the frame length and CRC, so finding it does not show that they followed.
static void test_sx128x_interface_half_done_setup_counts_as_lost()
{
    const meshtastic_Config_LoRaConfig saved = config.lora;
    RecordingHal &hal = freshHal();
    auto &iface = sx1280Interface(hal);
    auto &chip = sx128xModel(hal);
    sx128xUsePreset(iface, meshtastic_Config_LoRaConfig_ModemPreset_LONG_FAST);
    chip.refusedStatus = RADIOLIB_SX128X_STATUS_CMD_FAILED;
    chip.refuse = [&chip](const uint8_t *out, size_t) { // packet settings, once our sync word is in
        return out[0] == RADIOLIB_SX128X_CMD_SET_PACKET_PARAMS &&
               chip.read(RADIOLIB_SX128X_REG_SYNC_WORD_1_BYTE_3, 4) == std::vector<uint8_t>({0x2D, 0x4B, 0xD4, 0x93});
    };
    config.lora.modem_preset = meshtastic_Config_LoRaConfig_ModemPreset_FLRC_FAST;
    TEST_ASSERT_FALSE(iface.reconfigure());
    TEST_ASSERT_TRUE(chip.read(RADIOLIB_SX128X_REG_SYNC_WORD_1_BYTE_3, 4) == std::vector<uint8_t>({0x2D, 0x4B, 0xD4, 0x93}));
    TEST_ASSERT_TRUE(iface.fastModemConfigLost());

    chip.refuse = nullptr;
    TEST_ASSERT_TRUE(iface.reconfigure());
    TEST_ASSERT_FALSE(iface.fastModemConfigLost());
    config.lora = saved;
    initRegion();
}

// Carrier sense listens in RX, but a send has to be set up from standby.
static void test_sx128x_interface_sends_from_standby()
{
    const meshtastic_Config_LoRaConfig saved = config.lora;
    for (auto preset : {meshtastic_Config_LoRaConfig_ModemPreset_FLRC_FAST, meshtastic_Config_LoRaConfig_ModemPreset_GFSK_FAST}) {
        RecordingHal &hal = freshHal();
        auto &iface = sx1280Interface(hal);
        auto &chip = sx128xModel(hal);
        sx128xUsePreset(iface, preset);
        TEST_ASSERT_TRUE(chip.receiving);
        chip.commandsInRx = 0;
        TEST_ASSERT_FALSE(iface.isChannelActive());
        uint8_t payload[20] = {};
        TEST_ASSERT_EQUAL_INT16(RADIOLIB_ERR_NONE, iface.chipTransmit(payload, sizeof(payload)));
        TEST_ASSERT_EQUAL_INT(0, chip.commandsInRx);
        iface.startReceive();
    }
    config.lora = saved;
    initRegion();
}

// Grows here - each needs replies scripted per opcode:
//   readData() / getPacketLength(): a chip-reported length longer than the caller's buffer
//   getRSSI() / getSNR() / getPacketStatus(): decoding of known reply bytes
//   scanChannel(): CAD parameters and the CAD-done IRQ

static void runSx128xTests()
{
    RUN_TEST(test_sx128x_setFrequency_sends_rf_frequency);
    RUN_TEST(test_sx128x_fastModemConfigLost_reads_the_sync_word_back);
    RUN_TEST(test_sx128x_lora_modulation_setters_send_modulation_params);
    RUN_TEST(test_sx128x_coding_rate_long_interleaves_except_4_7);
    RUN_TEST(test_sx128x_packet_setters_send_packet_params);
    RUN_TEST(test_sx128x_other_setters_and_modes_succeed);
    RUN_TEST(test_sx128x_begin_reads_status_from_the_first_byte);
    RUN_TEST(test_sx128x_status_error_in_first_byte_fails_begin);
    RUN_TEST(test_sx128x_interface_sets_the_chip_up_for_each_fast_preset);
    RUN_TEST(test_sx128x_interface_goes_from_lora_to_flrc_gfsk_and_back);
    RUN_TEST(test_sx128x_interface_flrc_send_check_finds_a_reset_chip);
    RUN_TEST(test_sx128x_interface_half_done_setup_counts_as_lost);
    RUN_TEST(test_sx128x_interface_sends_from_standby);
}
