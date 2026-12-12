// SPDX-License-Identifier: GPL-3.0-or-later
#include "detectortelemetry.h"

#include "../lince_FireExitingGuisherController/applications/modbus_detector_telemetry.h"

namespace DetectorTelemetry {
namespace {
static_assert(Address == MODBUS_DETECTOR_ADDRESS);
static_assert(MaxDetectors == MODBUS_DETECTOR_MAX);
static_assert(RegisterCount == MODBUS_DETECTOR_REGISTERS);

// bms.c maps these bits from the same DetectorStatusEvt.fault source.
// Preserve the other detector-reported bits without assigning a meaning here.
constexpr quint16 SmokeFault = 0x02;
constexpr quint16 CoFault = 0x04;
constexpr quint16 TemperatureFault = 0x08;
constexpr quint16 FaultMask = 0x1f;
constexpr qint64 MaxTrendIntervalMs = 3000;

quint16 word(const QByteArray &payload, int reg)
{
    const auto hi = static_cast<quint8>(payload.at(2 * reg));
    const auto lo = static_cast<quint8>(payload.at(2 * reg + 1));
    return (quint16(hi) << 8) | lo;
}
} // namespace

std::optional<int> Reading::value(Field field) const
{
    if (link != LinkState::Online || !hasSample)
        return std::nullopt;
    switch (field) {
    case Field::Temperature:
        if (!(faultBits & TemperatureFault))
            return temperatureC;
        break;
    case Field::Smoke:
        if (!(faultBits & SmokeFault))
            return smokeMgM3;
        break;
    case Field::Co:
        if (!(faultBits & CoFault))
            return coPpm;
        break;
    case Field::Fault:
        return faultBits;
    }
    return std::nullopt;
}

std::optional<bool> Reading::metricFault(Field field) const
{
    if (link!=LinkState::Online || !hasSample) return std::nullopt;
    switch (field) {
    case Field::Temperature: return (faultBits & TemperatureFault)!=0;
    case Field::Smoke: return (faultBits & SmokeFault)!=0;
    case Field::Co: return (faultBits & CoFault)!=0;
    case Field::Fault: return std::nullopt;
    }
    return std::nullopt;
}

std::optional<Snapshot> decode(const QByteArray &payload, const QDateTime &receivedUtc)
{
    if (payload.size() != PayloadBytes || !receivedUtc.isValid() ||
        word(payload, 0) != MODBUS_DETECTOR_VERSION)
        return std::nullopt;
    const quint16 count = word(payload, 1);
    if (count == 0 || count > MaxDetectors)
        return std::nullopt;

    Snapshot result;
    result.receivedUtc = receivedUtc.toUTC();
    result.detectorCount = count;
    for (int i = 0; i < MaxDetectors; ++i) {
        const int base = 2 + 5 * i;
        const auto flags = word(payload, base);
        const auto temperature = word(payload, base + 1);
        const auto smoke = word(payload, base + 2);
        const auto co = word(payload, base + 3);
        const auto fault = word(payload, base + 4);
        if (i >= count) {
            if (flags || temperature || smoke || co || fault)
                return std::nullopt;
            continue;
        }
        constexpr quint16 knownFlags = MODBUS_DETECTOR_ONLINE | MODBUS_DETECTOR_MASKED |
                                      MODBUS_DETECTOR_CURRENT;
        const bool online = flags & MODBUS_DETECTOR_ONLINE;
        const bool masked = flags & MODBUS_DETECTOR_MASKED;
        const bool current = flags & MODBUS_DETECTOR_CURRENT;
        if ((flags & ~knownFlags) || (online && masked) || (current && !online))
            return std::nullopt;
        auto &reading = result.detectors[static_cast<size_t>(i)];
        reading.link = masked ? LinkState::Masked : online ? LinkState::Online : LinkState::Offline;
        reading.hasSample = current;
        if (!current) {
            if (temperature || smoke || co || fault)
                return std::nullopt;
            continue;
        }

        // Bounds follow detector.c's source encodings, not alarm thresholds.
        const int signedC = temperature & 0x8000u ? int(temperature) - 65536 : int(temperature);
        if (signedC < -40 || signedC > 164 || smoke > 516 || co > 2047 || (fault & ~FaultMask))
            return std::nullopt;
        reading.temperatureC = static_cast<qint16>(signedC);
        reading.smokeMgM3 = smoke;
        reading.coPpm = co;
        reading.faultBits = fault;
    }
    return result;
}

TrendSegments splitTrend(const std::deque<TrendSample> &samples, int index, Field field)
{
    TrendSegments result;
    if (index < 0 || index >= MaxDetectors)
        return result;
    std::optional<qint64> previous;
    for (const auto &sample : samples) {
        if (!sample.receivedUtc.isValid() || !sample.snapshot || index >= sample.snapshot->detectorCount) {
            previous.reset();
            continue;
        }
        const auto value = sample.snapshot->detectors[static_cast<size_t>(index)].value(field);
        if (!value) {
            previous.reset();
            continue;
        }
        const qint64 stamp = sample.receivedUtc.toMSecsSinceEpoch();
        // Do not draw across missing data, a stalled poll, or a PC clock adjustment.
        if (!previous || stamp <= *previous || stamp - *previous > MaxTrendIntervalMs)
            result.emplace_back();
        result.back().push_back({stamp, *value});
        previous = stamp;
    }
    return result;
}
} // namespace DetectorTelemetry
