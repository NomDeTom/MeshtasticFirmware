#pragma once

#include <stdint.h>

// Build flag for images with no room for GFSK/FLRC (STM32WL). Code behind HAS_FAST_MODEM or isFastModem() is then dropped by the
// compiler; virtual functions, which it would keep for their vtable slot, are left out with #if.
#if MESHTASTIC_EXCLUDE_FAST_MODEM
static constexpr bool HAS_FAST_MODEM = false;
#else
static constexpr bool HAS_FAST_MODEM = true;
#endif

enum RadioModulation : uint8_t { MODULATION_LORA = 0, MODULATION_GFSK, MODULATION_FLRC };

/// Sync word of every non-LoRa preset. No chip resets to it, so reading it back shows whether the chip kept its settings
static constexpr uint8_t FAST_SYNC_WORD[4] = {0x2D, 0x4B, 0xD4, 0x93};

/// Physical parameters of the FLRC / GFSK presets: SX128x at 2.4 GHz (FLRC and GFSK), SX126x sub-GHz (GFSK), LR2021 in
/// both bands.
struct FastModemParams {
    RadioModulation modulation = MODULATION_LORA;
    uint16_t bitrateKbps = 0; // raw on-air bit rate
    float bwKHz = 0;          // channel width, used for channel planning
    uint8_t crNum = 1;        // FLRC coding rate crNum/crDen (1/1 for GFSK)
    uint8_t crDen = 1;
    int8_t sensitivityDbm = 0; // datasheet (SX1280: PER 1 %; SX1262: BER 0.1 %, interpolated between its rows)
    float freqDevKHz = 0;      // GFSK deviation (at 2.4 GHz always bit rate / 4, modulation index 0.5)
    float rxBwKHz = 0;         // GFSK receiver filter, DSB (the SX128x picks its own from the bit rate)
};

/**
 * GFSK time on air in microseconds: preamble, 4-byte sync word, length field, payload, 2-byte CRC. The SX126x and SX128x
 * presets share the sync word and CRC but not the preamble (32 vs 24 bits) or the length field (8 vs 9 bits).
 */
inline uint32_t gfskPacketTimeUs(uint32_t pl, uint32_t bitrateKbps, uint32_t preambleBits, uint32_t lengthFieldBits)
{
    uint32_t bits = preambleBits + 32 + lengthFieldBits + 8 * pl + 16;
    return (bits * 1000 + bitrateKbps - 1) / bitrateKbps;
}

/// GFSK preamble: 32 bits sub-GHz, 24 at 2.4 GHz
static constexpr uint8_t GFSK_PREAMBLE_BITS_SUB_GHZ = 32;
static constexpr uint8_t GFSK_PREAMBLE_BITS_2G4 = 24;

/// FLRC preamble, the same on every chip. Bench (SX1280): 16 and 24 bits lost every packet at 650 kb/s CR 1/2; 32 bits worked
/// at every rate and CR
static constexpr uint8_t FLRC_PREAMBLE_BITS = 32;

/// Longest FLRC frame of the SX128x, header included. Nothing splits or refuses a longer packet, here or in RadioLib.
/// The LR2021 takes 511 bytes, so a longer packet from one reaches other LR2021s but no SX128x
static constexpr uint8_t FLRC_MAX_FRAME_LEN = 127;

/// FLRC CRC length. RadioLib's SX128x setCRC(2) gives this one: the chip's code 0x20 is 2 bytes in GFSK but 3 in FLRC
/// (SX1280 datasheet, table 14-39)
static constexpr uint8_t FLRC_CRC_BYTES = 3;

/// Time on air of an FLRC frame of len bytes (SX1280 datasheet 7.3.4, LR20xx 18.3), in microseconds
inline uint32_t flrcPacketTimeUs(uint32_t len, uint32_t bitrateKbps, uint8_t crNum, uint8_t crDen, uint32_t preambleBits)
{
    uint32_t uncoded = preambleBits + 21 + 32 + 16; // preamble, sync word header, sync word, header
    uint32_t raw = (len + FLRC_CRC_BYTES) * 8 + (crNum == crDen ? 0 : 6);
    uint32_t coded = raw * crDen / crNum;
    return (uncoded + coded) * 1000 / bitrateKbps;
}
