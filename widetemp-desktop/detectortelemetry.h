// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef DETECTORTELEMETRY_H
#define DETECTORTELEMETRY_H

#include <QByteArray>
#include <QDateTime>
#include <QMetaType>
#include <array>
#include <deque>
#include <optional>
#include <vector>

namespace DetectorTelemetry {

inline constexpr quint16 Address = 0x0080;
inline constexpr int MaxDetectors = 8;
inline constexpr quint16 RegisterCount = 2 + 5 * MaxDetectors;
inline constexpr quint16 PayloadBytes = 2 * RegisterCount;
inline constexpr int TrendSampleLimit = 300;

enum class LinkState { Unknown, Online, Offline, Masked };
enum class Field { Temperature, Smoke, Co, Fault };

struct Reading
{
    LinkState link = LinkState::Unknown;
    bool hasSample = false;
    qint16 temperatureC = 0;
    quint16 smokeMgM3 = 0;
    quint16 coPpm = 0;
    quint16 faultBits = 0;

    std::optional<int> value(Field field) const;
    std::optional<bool> metricFault(Field field) const;
};

struct Snapshot
{
    QDateTime receivedUtc;  // PC receive time, not detector acquisition time.
    int detectorCount = 0;
    std::array<Reading, MaxDetectors> detectors{};
};

// Decode an entire FC03 data payload (after the byte count). A bad payload is
// not a sample. This carries no device identity or control information.
std::optional<Snapshot> decode(const QByteArray &payload, const QDateTime &receivedUtc);

struct TrendSample
{
    QDateTime receivedUtc;
    std::optional<Snapshot> snapshot; // nullopt means the acquisition stream ended.
};

struct TrendPoint
{
    qint64 receiveMs;
    int value;
};
using TrendSegments = std::vector<std::vector<TrendPoint>>;
TrendSegments splitTrend(const std::deque<TrendSample> &samples, int index, Field field);

} // namespace DetectorTelemetry

Q_DECLARE_METATYPE(DetectorTelemetry::Snapshot)

#endif
