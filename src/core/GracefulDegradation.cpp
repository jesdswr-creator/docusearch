// ============================================================
// GracefulDegradation.cpp
// ============================================================

#include "GracefulDegradation.h"
#include "Logger.h"
#include "MemoryMonitor.h"
#include "ExtractionController.h"
#include "ocr/OcrWorkerPool.h"
#include "embeddings/EmbeddingController.h"

#ifdef Q_OS_WIN
#  include <windows.h>
#endif

namespace DocuSearch {

GracefulDegradation::GracefulDegradation(QObject* parent)
    : QObject(parent)
{

}

GracefulDegradation::~GracefulDegradation() {
    stopMonitoring();
}

QString GracefulDegradation::levelName(DegradationLevel level) {
    switch (level) {
        case DegradationLevel::Healthy:   return QStringLiteral("Healthy");
        case DegradationLevel::Warning:   return QStringLiteral("Warning");
        case DegradationLevel::Critical:  return QStringLiteral("Critical");
        case DegradationLevel::Emergency: return QStringLiteral("Emergency");
    }
    return QStringLiteral("Unknown");
}

void GracefulDegradation::startMonitoring() {
    if (auto* monitor = MemoryMonitor::instance())
        sampleConnection_ = connect(monitor, &MemoryMonitor::sampleUpdated,
                                    this, &GracefulDegradation::onMemoryCheck, Qt::UniqueConnection);
    onMemoryCheck();
}

void GracefulDegradation::stopMonitoring() { disconnect(sampleConnection_); }

void GracefulDegradation::onMemoryCheck() {
    auto* monitor = MemoryMonitor::instance();
    if (!monitor || !monitor->hasValidSample()) return;
    const auto newLevel = monitor->pressureLevel();
    if (newLevel == currentLevel_) return;
    currentLevel_ = newLevel;
    DS_INFO("Degradation", QString("System RAM available: %1 MiB (%2%) — %3")
        .arg(monitor->freeRAM()/(1024*1024)).arg(monitor->percentageFree()).arg(levelName(newLevel)));
    applyDegradation(newLevel);
    emit degradationLevelChanged(newLevel);
}

void GracefulDegradation::applyDegradation(DegradationLevel level) {
    const auto policy = backgroundPressurePolicy(level, healthyTickMs_);
    if (extractionCtrl_) {
        extractionCtrl_->setPaused(policy.extractionPaused);
        extractionCtrl_->setTickIntervalMs(policy.extractionTickMs);
    }
    if (embeddingCtrl_) {
        embeddingCtrl_->setPressureMode(policy.embeddingThrottled);
        embeddingCtrl_->setPaused(policy.embeddingPaused);
    }
    if (ocrPool_) {
        if (policy.ocrPaused && !ocrPausedByPressure_.exchange(true)) { ocrPool_->pause(); emit ocrPaused(); }
        else if (!policy.ocrPaused && ocrPausedByPressure_.exchange(false)) { ocrPool_->resume(); emit ocrResumed(); }
    }
    if (indexingPausedByPressure_.exchange(policy.extractionPaused) != policy.extractionPaused) {
        if (policy.extractionPaused) emit indexingPaused(); else emit indexingResumed();
    }
}

} // namespace DocuSearch
