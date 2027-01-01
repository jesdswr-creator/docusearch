#pragma once
#include <QtGlobal>
namespace DocuSearch {
enum class DegradationLevel { Healthy, Warning, Critical, Emergency };
inline DegradationLevel classifyMemory(qint64 available, qint64 total, DegradationLevel previous) {
    if (total <= 0 || available < 0 || available > total) return previous;
    constexpr qint64 MiB = 1024ll * 1024;
    const qint64 warning = qBound(1024*MiB, total/5, 2048*MiB);
    const qint64 critical = qBound(512*MiB, total/10, 1024*MiB);
    const qint64 emergency = qBound(256*MiB, total/20, 512*MiB);
    if (available < emergency || (previous == DegradationLevel::Emergency && available < emergency*5/4))
        return DegradationLevel::Emergency;
    if (available < critical || (previous >= DegradationLevel::Critical && available < critical*5/4))
        return DegradationLevel::Critical;
    if (available < warning || (previous >= DegradationLevel::Warning && available < warning*5/4))
        return DegradationLevel::Warning;
    return DegradationLevel::Healthy;
}
struct BackgroundPressurePolicy {
    bool extractionPaused, ocrPaused, embeddingPaused, embeddingThrottled;
    int extractionTickMs;
};
inline BackgroundPressurePolicy backgroundPressurePolicy(DegradationLevel level, int baseTickMs) {
    const bool emergency = level == DegradationLevel::Emergency;
    const bool critical = level >= DegradationLevel::Critical;
    const bool warning = level >= DegradationLevel::Warning;
    return {emergency, critical, emergency, warning,
            critical ? qMax(baseTickMs, 1000) : warning ? qMax(baseTickMs, 500) : baseTickMs};
}
}
