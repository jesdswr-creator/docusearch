#include "../src/ui/AiStatusPresentation.h"
#include <cstring>
#include <iostream>

using namespace DocuSearch;

int main() {
    const AiIndexActivity activities[] = {
        AiIndexActivity::Idle, AiIndexActivity::Indexing,
        AiIndexActivity::Rebuilding, AiIndexActivity::Throttled,
        AiIndexActivity::Paused
    };
    int checks = 0;
    const auto require = [&](bool condition, const char* message) {
        ++checks;
        if (!condition) { std::cerr << message << "\n"; return false; }
        return true;
    };
    bool ok = true;
    for (const bool enabled : {false, true}) {
        for (const auto activity : activities) {
            const auto loading = describeAiStatus(AiModelState::Loading, enabled, activity);
            ok &= require(!std::strcmp(loading.label, "Loading") && !loading.highlighted &&
                          !loading.switchEnabled, "loading must not show ON or enable toggle");
            const auto failed = describeAiStatus(AiModelState::Unavailable, enabled, activity);
            ok &= require(!std::strcmp(failed.label, "Unavailable") && !failed.highlighted &&
                          !failed.switchEnabled, "unavailable must never present AI as ON");
            const auto ready = describeAiStatus(AiModelState::Ready, enabled, activity);
            ok &= require(!std::strcmp(ready.label, enabled ? "ON" : "OFF") &&
                          ready.highlighted == enabled && ready.switchEnabled,
                          "the label must stay unchanged throughout background work");
            ok &= require(std::strlen(ready.background) > 0, "background detail must be present");
            if (activity == AiIndexActivity::Paused)
                ok &= require(std::strstr(ready.background, "paused") != nullptr,
                              "pressure pause must explain background work, not disable search");
            if (activity == AiIndexActivity::Throttled)
                ok &= require(std::strstr(ready.background, "throttled") != nullptr,
                              "throttle must explain background work, not disable search");
        }
    }
    if (!ok) return 1;
    std::cout << checks << " AI status assertions passed\n";
    return 0;
}
