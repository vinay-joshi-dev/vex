#pragma once

#include <QDateTime>
#include <QString>
#include <QTimeZone>

#include <cstdint>

namespace chronovault::desktop {

inline QString format_bytes_qt(std::uint64_t bytes) {
    static constexpr const char* kUnits[] = {"B", "KiB", "MiB", "GiB", "TiB"};
    double val = static_cast<double>(bytes);
    int idx = 0;
    while (val >= 1024.0 && idx < 4) {
        val /= 1024.0;
        ++idx;
    }
    return QString("%1 %2").arg(val, 0, 'f', idx == 0 ? 0 : 2).arg(kUnits[idx]);
}

inline QString format_timestamp_ns(std::int64_t ns) {
    if (ns <= 0) {
        return QStringLiteral("-");
    }
    const qint64 ms = static_cast<qint64>(ns / 1000000LL);
    const QDateTime dt = QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::utc()).toLocalTime();
    return dt.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
}

inline QString short_hex(const QString& hex, int keep = 12) {
    if (hex.size() <= keep) {
        return hex;
    }
    return hex.left(keep) + QStringLiteral("...");
}

}  // namespace chronovault::desktop
