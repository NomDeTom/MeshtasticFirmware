#pragma once

// An LR2021 that remembers its packet type, for the LR20x0Interface tests that run the driver's own chip setup.
// Sx12xxModel.h does the same for the chips with 8-bit opcodes; here opcodes are 16 bits and a reply comes back in the
// next transaction, behind two status bytes.

#include "RecordingHal.h"

class Lr2021Model
{
  public:
    // Answers for hal until its next reset().
    void attach(RecordingHal &hal)
    {
        reset();
        rssiRaw = 120;
        hal.chip = [this](const uint8_t *out, size_t len, uint8_t *in) { transfer(out, len, in); };
    }

    // What a brownout leaves: no longer in FLRC or GFSK.
    void reset()
    {
        packetType = RADIOLIB_LR2021_PACKET_TYPE_LORA;
        reply.clear();
        refused = lastRefused = false;
    }

    uint8_t packetType = RADIOLIB_LR2021_PACKET_TYPE_LORA;
    uint8_t rssiRaw = 120; // -dBm
    bool refused = false;  // a LoRa, GFSK or FLRC command arrived in another packet type since reset()

  private:
    void transfer(const uint8_t *out, size_t len, uint8_t *in)
    {
        // Status, then the reply to the command before, or the IRQ flags where that one had none: none set
        memset(in, 0, len);
        if (len > 0)
            in[0] = lastRefused ? RADIOLIB_LRXXXX_STAT_1_CMD_FAIL : RADIOLIB_LRXXXX_STAT_1_CMD_OK;
        for (size_t i = 0; i < reply.size() && i + 2 < len; i++)
            in[i + 2] = reply[i];
        reply.clear();
        lastRefused = false;

        const uint16_t op = len >= 2 ? (out[0] << 8) | out[1] : RADIOLIB_LR2021_CMD_NOP;
        if (op == RADIOLIB_LR2021_CMD_SET_PACKET_TYPE && len > 2)
            packetType = out[2];
        else if (op == RADIOLIB_LR2021_CMD_GET_PACKET_TYPE)
            reply = {packetType};
        else if (op == RADIOLIB_LR2021_CMD_GET_VERSION)
            reply = {0x01, 0x18};
        else if (op == RADIOLIB_LR2021_CMD_GET_RSSI_INST)
            reply = {rssiRaw, 0};
        else if (op >= RADIOLIB_LR2021_CMD_SET_LORA_MODULATION_PARAMS && op <= RADIOLIB_LR2021_CMD_SET_LORA_HOPPING)
            lastRefused = packetType != RADIOLIB_LR2021_PACKET_TYPE_LORA;
        else if (op >= RADIOLIB_LR2021_CMD_SET_GFSK_MODULATION_PARAMS && op <= RADIOLIB_LR2021_CMD_SET_GFSK_ADDRESS)
            lastRefused = packetType != RADIOLIB_LR2021_PACKET_TYPE_GFSK;
        else if (op >= RADIOLIB_LR2021_CMD_SET_FLRC_MODULATION_PARAMS && op <= RADIOLIB_LR2021_CMD_SET_FLRC_SYNCWORD)
            lastRefused = packetType != RADIOLIB_LR2021_PACKET_TYPE_FLRC;
        refused |= lastRefused;
    }

    std::vector<uint8_t> reply;
    bool lastRefused = false;
};
