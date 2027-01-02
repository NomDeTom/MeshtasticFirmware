#pragma once

// An LR2021 that remembers its packet type, for the LR20x0Interface tests that run the driver's own chip setup.
// Sx12xxModel.h does the same for the chips with 8-bit opcodes; here opcodes are 16 bits and a reply comes back in the
// next transaction, behind two status bytes.

#include "RecordingHal.h"
#include <functional>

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

    // What a brownout leaves. The datasheet does not give the packet type, so a test can choose it.
    void reset(uint8_t type = RADIOLIB_LR2021_PACKET_TYPE_LORA)
    {
        packetType = type;
        resetSource = 1;
        irq = 0;
        refuse = nullptr;
        receiving = false;
        commandsInRx = 0;
        reply.clear();
        refused = lastRefused = false;
    }

    uint8_t packetType = RADIOLIB_LR2021_PACKET_TYPE_LORA;
    uint8_t rssiRaw = 120;   // -dBm
    uint8_t resetSource = 1; // 1: power-on or brownout; GetStatus clears it
    uint32_t irq = 0;
    bool receiving = false;
    int commandsInRx = 0; // SetTx and modem settings sent while receiving, where the datasheet wants standby first
    std::function<bool(const uint8_t *out, size_t len)> refuse; // commands to refuse that the chip would take
    bool refused = false; // a LoRa, GFSK or FLRC command arrived in another packet type since reset()

  private:
    void transfer(const uint8_t *out, size_t len, uint8_t *in)
    {
        // Status, then the reply to the command before, or the IRQ flags where that one had none: none set
        memset(in, 0, len);
        if (len > 0)
            in[0] = lastRefused ? RADIOLIB_LRXXXX_STAT_1_CMD_FAIL : RADIOLIB_LRXXXX_STAT_1_CMD_OK;
        if (len > 1)
            in[1] = resetSource << 4;
        for (size_t i = 0; reply.empty() && i < 4 && i + 2 < len; i++)
            in[i + 2] = irq >> (24 - 8 * i);
        for (size_t i = 0; i < reply.size() && i + 2 < len; i++)
            in[i + 2] = reply[i];
        reply.clear();
        lastRefused = false;

        const uint16_t op = len >= 2 ? (out[0] << 8) | out[1] : RADIOLIB_LR2021_CMD_NOP;
        if (receiving && (op == RADIOLIB_LR2021_CMD_SET_TX || op == RADIOLIB_LR2021_CMD_SET_PACKET_TYPE ||
                          op == RADIOLIB_LR2021_CMD_SET_GFSK_PACKET_PARAMS || op == RADIOLIB_LR2021_CMD_SET_FLRC_PACKET_PARAMS))
            commandsInRx++;
        if (op == RADIOLIB_LR2021_CMD_SET_RX)
            receiving = true;
        else if (op == RADIOLIB_LR2021_CMD_SET_STANDBY || op == RADIOLIB_LR2021_CMD_SET_TX)
            receiving = false;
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
        else if (op == RADIOLIB_LR2021_CMD_GET_STATUS)
            resetSource = 0;
        refused |= lastRefused;
        if (refuse && refuse(out, len))
            lastRefused = true;
    }

    std::vector<uint8_t> reply;
    bool lastRefused = false;
};
