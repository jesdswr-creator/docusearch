// ============================================================
// MemoryMonitor.cpp
// ============================================================

#include "MemoryMonitor.h"
#include "Logger.h"
#include "BackgroundWorkload.h"
#include "Config.h"

#ifdef Q_OS_WIN
#  include <windows.h>
#endif

namespace DocuSearch {

MemoryMonitor* MemoryMonitor::s_instance = nullptr;

MemoryMonitor* MemoryMonitor::instance() {
    return s_instance;
}

MemoryMonitor::MemoryMonitor(QObject* parent)
    : QObject(parent)
{
    s_instance = this;
    m_timer = new QTimer(this);
    m_timer->setTimerType(Qt::CoarseTimer);
    connect(m_timer, &QTimer::timeout, this, &MemoryMonitor::checkMemory);
}

MemoryMonitor::~MemoryMonitor() {
    stopMonitoring();
    if (s_instance == this) s_instance = nullptr;
}

void MemoryMonitor::startMonitoring() {
    if (!m_timer->isActive())
        m_timer->start(2000);
    checkMemory();
}

void MemoryMonitor::stopMonitoring() {
    if (m_timer) m_timer->stop();
}

int MemoryMonitor::sampleCpuPercent() {
#ifdef Q_OS_WIN
    FILETIME idle, kernel, user;
    if (!GetSystemTimes(&idle, &kernel, &user)) return m_cpuPercent.load();
    auto toU64 = [](const FILETIME& ft) -> quint64 {
        return (static_cast<quint64>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    };
    const quint64 idleNow   = toU64(idle);
    const quint64 kernelNow = toU64(kernel);
    const quint64 userNow   = toU64(user);
    if (m_prevKernel == 0) {
        m_prevIdle = idleNow;
        m_prevKernel = kernelNow;
        m_prevUser = userNow;
        return 0;
    }
    const quint64 idleDelta   = idleNow - m_prevIdle;
    const quint64 kernelDelta = kernelNow - m_prevKernel;
    const quint64 userDelta   = userNow - m_prevUser;
    m_prevIdle = idleNow;
    m_prevKernel = kernelNow;
    m_prevUser = userNow;
    const quint64 total = kernelDelta + userDelta;
    if (total == 0 || idleDelta > total) return m_cpuPercent.load();
    // Kernel time includes idle time on Windows.
    const int busy = static_cast<int>(((total - idleDelta) * 100) / total);
    return qBound(0, busy, 100);
#else
    return 0;
#endif
}

void MemoryMonitor::checkMemory() {
    bool valid = false;
#ifdef Q_OS_WIN
    MEMORYSTATUSEX mem = {};
    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem) && mem.ullTotalPhys > 0 && mem.ullAvailPhys <= mem.ullTotalPhys) {
        const auto free = static_cast<qint64>(mem.ullAvailPhys);
        const auto total = static_cast<qint64>(mem.ullTotalPhys);
        m_freeRAM.store(free);
        m_totalRAM.store(total);
        m_percentFree.store(static_cast<int>((mem.ullAvailPhys * 100) / mem.ullTotalPhys));
        m_pressureLevel.store(classifyMemory(free, total, m_pressureLevel.load()));
        valid = true;
    }
#endif
    m_sampleValid.store(valid);
    m_cpuPercent.store(sampleCpuPercent());
    bool recentInput = false;
#ifdef Q_OS_WIN
    LASTINPUTINFO li = {};
    li.cbSize = sizeof(li);
    if (GetLastInputInfo(&li))
        recentInput = static_cast<DWORD>(GetTickCount() - li.dwTime) < 5000;
#endif
    const auto settings = Config::instance().load();
    BackgroundWorkload::instance().update(
        valid ? m_totalRAM.load() / (1024 * 1024) : 0,
        static_cast<int>(m_pressureLevel.load()), m_cpuPercent.load(),
        recentInput, settings.cpuTargetPct, settings.cpuPauseThresholdPct,
        settings.pauseOnHeavyLoad);
    emit sampleUpdated();
}

} // namespace DocuSearch
