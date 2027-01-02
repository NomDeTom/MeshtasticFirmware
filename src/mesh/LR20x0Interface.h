#pragma once
#if RADIOLIB_EXCLUDE_LR2021 != 1
#include "RadioLibInterface.h"

// After TX_DONE the LR2021 waits in standby for the radio thread to restart RX, which a main-loop hold can stretch. With the
// readout task, the TX_DONE interrupt has the task restart it instead.
//
// Restarting RX after a frame is a standby and the whole RX setup again, deaf throughout, where a continuous RX is still
// listening. We keep that RX running instead, checking the chip is still in RX first.

/// RadioLib's driver with our GFSK frame, which it cannot describe: it makes the receiver wait for the whole preamble, and
/// has no SX128x frame (9-bit length field). So its packet settings are replaced between staging and the start of RX or TX.
template <class T> class Lr20x0Radio : public T
{
  public:
    using T::T;

    enum GfskFrame : uint8_t { GFSK_FRAME_OFF, GFSK_FRAME_SX126X, GFSK_FRAME_SX128X };
    GfskFrame gfskFrame = GFSK_FRAME_OFF;

    int16_t stageMode(RadioModeType_t mode, RadioModeConfig_t *cfg) override
    {
        const int16_t res = T::stageMode(mode, cfg);
        if (gfskFrame == GFSK_FRAME_OFF || res != RADIOLIB_ERR_NONE)
            return res;
        const bool sx128x = gfskFrame == GFSK_FRAME_SX128X;
        // In RX the length is the longest frame to accept
        const size_t len = mode == RADIOLIB_RADIO_MODE_TX ? cfg->transmit.len : RADIOLIB_LR2021_MAX_PACKET_LENGTH;
        const uint8_t params[] = {
            0, sx128x ? GFSK_PREAMBLE_BITS_2G4 : GFSK_PREAMBLE_BITS_SUB_GHZ, PREAMBLE_DETECT_BITS,
            (uint8_t)(sx128x ? RADIOLIB_LR2021_GFSK_OOK_PACKET_FORMAT_VARIABLE_9BIT
                             : RADIOLIB_LR2021_GFSK_OOK_PACKET_FORMAT_VARIABLE_8BIT),
            (uint8_t)(len >> 8), (uint8_t)len,
            // The SX128x datasheet knows no inverted CRC. Low bit: whitening on
            (uint8_t)((sx128x ? RADIOLIB_LR2021_GFSK_OOK_CRC16 : RADIOLIB_LR2021_GFSK_OOK_CRC16_INV) << 4 | 1)};
        return writeChecked(RADIOLIB_LR2021_CMD_SET_GFSK_PACKET_PARAMS, params, sizeof(params));
    }

    /// Send a command and read its verdict. The chip gives it on the next transfer, which here would be the one that
    /// starts the radio
    int16_t writeChecked(uint16_t cmd, const uint8_t *data, size_t len)
    {
        Module *mod = this->getMod();
        int16_t res = mod->SPIwriteStream(cmd, data, len, true, true);
#if !RADIOLIB_SPI_PARANOID
        if (res == RADIOLIB_ERR_NONE && mod->spiConfig.checkStatusCb)
            res = mod->spiConfig.checkStatusCb(mod);
#endif
        return res;
    }

  private:
    // Semtech recommends 8 or 16 bits (SX1262 datasheet 6.2.2.1); the rest of the preamble is for the receiver to settle
    static constexpr uint8_t PREAMBLE_DETECT_BITS = 16;
};

/**
 * \brief Adapter for LR20x0 radio family. Implements common logic for child classes.
 * \tparam T RadioLib module type for LR20x0, e.g. LR2021.
 */
template <class T> class LR20x0Interface : public RadioLibInterface
{
  public:
    LR20x0Interface(LockingArduinoHal *hal, RADIOLIB_PIN_TYPE cs, RADIOLIB_PIN_TYPE irq, RADIOLIB_PIN_TYPE rst,
                    RADIOLIB_PIN_TYPE busy);

    /// Initialise the Driver transport hardware and software.
    /// Make sure the Driver is properly configured before calling init().
    /// \return true if initialisation succeeded.
    virtual bool init() override;

    /// Apply any radio provisioning changes
    /// Make sure the Driver is properly configured before calling init().
    /// \return true if initialisation succeeded.
    virtual bool reconfigure() override;

    /// Prepare hardware for sleep.  Call this _only_ for deep sleep, not needed for light sleep.
    virtual bool sleep() override;

    // A GFSK sync word that did not match leaves SyncFail set until the next RX start. It is no frame on its way
    bool isIRQPending() override
    {
        // Noise alone sets off the preamble flag in FLRC and GFSK, and this chip reports flags that are not enabled
        const uint32_t ignored = RADIOLIB_LR2021_IRQ_SYNC_FAIL | (isFastModem() ? RADIOLIB_LR2021_IRQ_PREAMBLE_DETECTED : 0UL);
        return (lora.getIrqFlags() & ~ignored) != 0;
    }

#if !MESHTASTIC_EXCLUDE_FAST_MODEM
    bool supportsModulation(RadioModulation) override { return true; }

    bool fastModemConfigLost() override;
#endif

#ifdef LR20X0_AGC_RESET
    bool resetAGC() override;
#endif

  protected:
    /**
     * Specific module instance
     */
    Lr20x0Radio<T> lora;

    int16_t getCurrentRSSI() override;

    /**
     * Glue functions called from ISR land
     */
    virtual void clearRadioIsr() override;

    /**
     * Enable a particular ISR callback glue function
     */
    virtual void setRadioIsr(void (*callback)()) override { lora.setIrqAction(callback); }

    /** can we detect a LoRa preamble on the current channel? */
    virtual bool isChannelActive() override;

    /** are we actively receiving a packet (only called during receiving state) */
    virtual bool isActivelyReceiving() override;

    /**
     * Start waiting to receive a message
     */
    virtual void startReceive() override;

    /**
     *  We override to turn on transmitter power as needed.
     */
    virtual void configHardwareForSend() override;

    /**
     * Add SNR data to received messages
     */
    virtual void addReceiveMetadata(meshtastic_MeshPacket *mp) override;

    virtual void setStandby() override;

    // GetLoraPacketStatus's coding rate accumulates the bitwise OR of every received header's rate since reset,
    // so one frame at another rate corrupts it for the session - it even reports values DS Table 9-4 does not define.
    // The frame was already decoded on its own header's rate, so time received frames on the configured one.
    uint32_t getPacketTime(uint32_t pl, bool received) override
    {
        return isFastModem() ? fastPacketTimeMsec(pl) : computePacketTime(lora, pl, received, false);
    }

    // LR2021 works in both bands. 4 sub-GHz is Table 6-19's row we use; 8 on 2.4 GHz matches SX1280,
    // the other part sharing that band, so one mesh keeps one CW slot.
    uint8_t getCadSymbolCountSubGhz() const override { return 4; }
    uint8_t getCadSymbolCountWideLora() const override { return 8; }

    /** Empty the TX FIFO of anything an earlier TX left behind, then hand the packet to RadioLib */
    int16_t launchTransmit(size_t numbytes) override;

    /** Empty the RX FIFO of a frame nothing read out: RadioLib empties it only at the end of readData() */
    void discardUnreadRxFrame() override;

    /** The RX FIFO's fill level against the frame length the chip reports; true where the level cannot be read */
    bool rxFifoHoldsFrame(size_t len) override;

    /** DC-DC regulator after every begin(), LDO if the variant defines LR2021_REGULATOR_LDO. Warn-only. */
    void applyRegulator();

  private:
    RadioModulation activeModulation = MODULATION_LORA; // modem last programmed in the chip

    /** begin() for the configured modem: LoRa, or the FLRC or GFSK preset in fastModem. Resets the chip. */
    int16_t beginModem(float freq, float tcxoVoltage);
    int16_t beginGfsk(float freq, float tcxoVoltage);
    uint32_t fastPacketTimeMsec(uint32_t pl);
    uint8_t crcBytes() const { return isFastModem() && fastModem.modulation == MODULATION_FLRC ? FLRC_CRC_BYTES : 2; }

    /** The fast modem is set up in full: watch the chip for a reset from here */
    void noteFastSetupDone();
    bool fastSetupDone = false;    // false from the start of a setup until all of it went in
    bool resetSourceWorks = false; // the chip cleared its reset source when asked, so a new one means a new reset

    /** Send a command whose getter RadioLib keeps private, and read its reply; false on SPI failure */
    bool readCommand(uint16_t cmd, uint8_t *buff, size_t len);

    /** A FIFO's fill level in bytes, from GET_TX_FIFO_LEVEL or GET_RX_FIFO_LEVEL; false on SPI failure */
    bool readFifoLevel(uint16_t cmd, uint16_t &level);

    /** Chip-side re-init shared by the band-hop and recovery paths: front-end GPIOs, begin(), CRC, RF switch, RX gain */
    bool fullBegin(float freq);

    /** Board LF PA table after begin(); HF keeps RadioLib default. Warn-only on setOutputPower miss. */
    void applyCustomLfPaTable(float freq);

    /** Point RadioLib at the board LF PA table inside 500-1000 MHz, back at its default outside it. */
    void selectLfPaTable(float freq);

    /** setStandby()'s body, returning the standby error instead of asserting - for callers that can recover */
    int16_t trySetStandby();

#ifdef MESHTASTIC_RX_READOUT_TASK
    bool rearmReceiveFromIsr() override;
    void rearmReceiveFromTask() override;
    bool adoptReceiveArmedFromIsr() override;
    enum RearmState : uint8_t { REARM_NONE, REARM_PENDING, REARM_ARMED, REARM_FAILED };
    volatile uint8_t rearmState = REARM_NONE;
    volatile int16_t rearmErr = 0;
#endif

    /** The chip's two status bytes, stat1 and stat2; false on SPI failure */
    bool readStat(uint8_t (&stat)[2]);

    /** The chip's mode (stat2 bits 2..0, as the LR20X0_CHIP_MODE_* below), waiting out a passing FS; 0xFF on SPI failure */
    uint8_t readChipMode();
    static constexpr uint8_t LR20X0_CHIP_MODE_STBY_RC = 1;
    static constexpr uint8_t LR20X0_CHIP_MODE_STBY_XOSC = 2;
    static constexpr uint8_t LR20X0_CHIP_MODE_FS = 3;
    static constexpr uint8_t LR20X0_CHIP_MODE_RX = 4;
    static constexpr uint8_t LR20X0_CHIP_MODE_TX = 5;

    /** RX was armed continuous and nothing has put the chip into standby since */
    bool rxArmedContinuous = false;
    bool resumeRunningReceive() override;

    /** Recover a chip that lost its runtime state via the same full begin() the band-hop path uses */
    bool recoverChipStateLoss() override { return fullBegin(getFreq()); }
};
#endif
