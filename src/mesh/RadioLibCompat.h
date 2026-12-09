#pragma once

#include <RadioLib.h>
#include <cmath>

// Meshtastic keeps frequencies in MHz and bandwidths in kHz; RadioLib 8 takes Hz.
inline uint32_t radiolibFreqHz(float mhz)
{
    return (uint32_t)(mhz * 1000000.0f + 0.5f);
}

inline uint32_t radiolibBandwidthHz(float khz)
{
    return (uint32_t)(khz * 1000.0f + 0.5f);
}

inline RadioLibTCXOVoltage_t radiolibTcxoVoltage(float volts)
{
    static const struct {
        float volts;
        RadioLibTCXOVoltage_t voltage;
    } levels[] = {{1.6f, RadioLibTCXOVoltage_t::Voltage1V6}, {1.7f, RadioLibTCXOVoltage_t::Voltage1V7},
                  {1.8f, RadioLibTCXOVoltage_t::Voltage1V8}, {2.2f, RadioLibTCXOVoltage_t::Voltage2V2},
                  {2.4f, RadioLibTCXOVoltage_t::Voltage2V4}, {2.7f, RadioLibTCXOVoltage_t::Voltage2V7},
                  {3.0f, RadioLibTCXOVoltage_t::Voltage3V0}, {3.3f, RadioLibTCXOVoltage_t::Voltage3V3}};

    if (volts < 1.5f)
        return RadioLibTCXOVoltage_t::VoltageNone;
    RadioLibTCXOVoltage_t best = RadioLibTCXOVoltage_t::Voltage1V6;
    float bestDelta = std::fabs(volts - levels[0].volts);
    for (const auto &level : levels) {
        const float delta = std::fabs(volts - level.volts);
        if (delta < bestDelta) {
            best = level.voltage;
            bestDelta = delta;
        }
    }
    return best;
}

inline float radiolibTcxoVolts(RadioLibTCXOVoltage_t voltage)
{
    switch (voltage) {
    case RadioLibTCXOVoltage_t::Voltage1V6:
        return 1.6f;
    case RadioLibTCXOVoltage_t::Voltage1V7:
        return 1.7f;
    case RadioLibTCXOVoltage_t::Voltage1V8:
        return 1.8f;
    case RadioLibTCXOVoltage_t::Voltage2V2:
        return 2.2f;
    case RadioLibTCXOVoltage_t::Voltage2V4:
        return 2.4f;
    case RadioLibTCXOVoltage_t::Voltage2V7:
        return 2.7f;
    case RadioLibTCXOVoltage_t::Voltage3V0:
        return 3.0f;
    case RadioLibTCXOVoltage_t::Voltage3V3:
        return 3.3f;
    default:
        return 0.0f;
    }
}
