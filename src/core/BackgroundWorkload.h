#pragma once

// Admission for background extraction, OCR and document embeddings only.
// Foreground search and manual user actions never wait on this gate.
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

namespace DocuSearch {
enum class WorkLane { Extract, Ocr, Embed };
struct WorkloadLimits {
    int totalSlots = 1;
    int ocrSlots = 1;
    bool cpuPaused = false;
};
inline WorkloadLimits workloadLimits(std::int64_t ramMiB, int pressure,
                                     int cpuPct, bool recentInput, int cpuTarget,
                                     int pauseThreshold, bool pauseOnHigh,
                                     bool previouslyCpuPaused) {
    // Pressure: 0 Healthy, 1 Warning, 2 Critical, 3 Emergency.
    const int high = std::clamp(pauseThreshold, 1, 100);
    const int low = std::max(0, high - 10);
    const bool pauseCpu = pauseOnHigh &&
        (cpuPct >= high || (previouslyCpuPaused && cpuPct >= low));
    const bool constrained = ramMiB < 8192 || pressure >= 1 || recentInput ||
                             cpuPct >= std::clamp(cpuTarget, 1, 100);
    const int total = pauseCpu || pressure >= 3 ? 0 : constrained ? 1 : 2;
    return {total, pressure >= 2 ? 0 : std::min(total, constrained ? 1 : 2), pauseCpu};
}

class BackgroundWorkload {
    using Clock = std::chrono::steady_clock;
    struct State {
        std::mutex mutex;
        std::array<int,3> active{};
        std::array<Clock::time_point,3> pendingUntil{};
        WorkloadLimits limits{};
        int next = 0;
        int residentOcr = 0;
    };
    struct PermitKey {};
public:
    class Permit {
    public:
        Permit(PermitKey, std::shared_ptr<State> state, int lane)
            : state_(std::move(state)), lane_(lane) {}
        Permit(const Permit&) = delete;
        Permit& operator=(const Permit&) = delete;
        ~Permit() { release(); }
        void release() {
            std::lock_guard<std::mutex> lock(state_->mutex);
            if (active_) {
                --state_->active[lane_];
                active_ = false;
            }
        }
    private:
        friend class BackgroundWorkload;
        std::shared_ptr<State> state_; // safe even if governor has been destroyed
        int lane_;
        bool active_ = false;
    };
    class OcrDocument {
    public:
        OcrDocument(PermitKey, std::shared_ptr<State> state) : state_(std::move(state)) {}
        OcrDocument(const OcrDocument&) = delete;
        OcrDocument& operator=(const OcrDocument&) = delete;
        ~OcrDocument() {
            std::lock_guard<std::mutex> lock(state_->mutex);
            if (active_) --state_->residentOcr;
        }
    private:
        friend class BackgroundWorkload;
        std::shared_ptr<State> state_;
        bool active_ = false;
    };
    static BackgroundWorkload& instance() {
        static BackgroundWorkload state;
        return state;
    }
    void update(std::int64_t ramMiB, int pressure, int cpuPct, bool recentInput,
                int cpuTarget, int pauseThreshold, bool pauseOnHigh) {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->limits = workloadLimits(ramMiB, pressure, cpuPct, recentInput,
            cpuTarget, pauseThreshold, pauseOnHigh, state_->limits.cpuPaused);
    }
    std::shared_ptr<Permit> tryEnter(WorkLane lane) {
        std::lock_guard<std::mutex> lock(state_->mutex);
        auto& s = *state_;
        const int i = static_cast<int>(lane);
        const auto allowed = [&s](int j) {
            return s.active[j] < (j == static_cast<int>(WorkLane::Ocr) ? s.limits.ocrSlots : 1);
        };
        if (s.limits.totalSlots == 0 || !allowed(i)) return {};
        const auto now = Clock::now();
        // Nonblocking callers (incl. extraction's 700ms timer) register
        // demand for three seconds. Expiry means a cancelled/idle lane
        // cannot reserve a slot forever. Rotate across requesting lanes.
        s.pendingUntil[i] = now + std::chrono::seconds(3);
        if (s.active[0] + s.active[1] + s.active[2] >= s.limits.totalSlots) return {};
        for (int step = 0; step < 3; ++step) {
            const int j = (s.next + step) % 3;
            if (!allowed(j) || s.pendingUntil[j] <= now) continue;
            if (j != i) return {};
            auto permit = std::make_shared<Permit>(PermitKey{}, state_, i);
            ++s.active[i];
            permit->active_ = true;
            s.pendingUntil[i] = {};
            s.next = (i + 1) % 3;
            return permit;
        }
        return {};
    }
    // A raster/PDF can remain resident while OCR yields its compute
    // permit. Bound those inputs independently.
    std::shared_ptr<OcrDocument> tryReserveOcrDocument() {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (state_->residentOcr >= state_->limits.ocrSlots) return {};
        auto doc = std::make_shared<OcrDocument>(PermitKey{}, state_);
        ++state_->residentOcr;
        doc->active_ = true;
        return doc;
    }
    template<class IsCancelled, class IsEligible>
    std::shared_ptr<Permit> waitEnter(WorkLane lane, IsCancelled cancelled, IsEligible eligible) {
        while (!cancelled()) {
            if (eligible()) {
                auto permit = tryEnter(lane);
                if (permit) return permit;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        withdraw(lane);
        return {};
    }
    // Cancelled/finished demand should not reserve a fairness turn.
    void withdraw(WorkLane lane) {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->pendingUntil[static_cast<int>(lane)] = {};
    }
    WorkloadLimits limits() const {
        std::lock_guard<std::mutex> lock(state_->mutex);
        return state_->limits;
    }
    bool cpuPaused() const { return limits().cpuPaused; }
private:
    std::shared_ptr<State> state_ = std::make_shared<State>();
};
} // namespace DocuSearch
