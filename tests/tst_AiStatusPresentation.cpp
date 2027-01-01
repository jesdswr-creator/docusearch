#include "../src/ui/AiStatusPresentation.h"
#include "../src/ui/AiSearchSummary.h"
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
    const auto lexical = describeNoNewAiResults(0.70f, 0.45f, 1);
    ok &= require(lexical.find("70%") != std::string::npos &&
                  lexical.find("45%") != std::string::npos &&
                  lexical.find("too few") != std::string::npos &&
                  lexical.find("Settings") == std::string::npos &&
                  lexical.find("below") == std::string::npos,
                  "70% at 45% with lexical rejection must not suggest lowering threshold");
    const auto low = describeNoNewAiResults(0.32f, 0.45f, 0);
    ok &= require(low.find("32%") != std::string::npos &&
                  low.find("below the 45%") != std::string::npos &&
                  low.find("AI Search") != std::string::npos &&
                  low.find("safeguards") != std::string::npos,
                  "below-threshold score accurately identifies AI Search tab and safeguards");
    const auto guarded = describeNoNewAiResults(0.70f, 0.45f, 0);
    ok &= require(guarded.find("70%") != std::string::npos &&
                  guarded.find("other relevance") != std::string::npos &&
                  guarded.find("Settings") == std::string::npos,
                  "above threshold without known rejection explains eligibility, not speculation");
    const auto unknown = describeNoNewAiResults(-1.0f, 0.45f, 0);
    ok &= require(unknown.find("No comparable") != std::string::npos &&
                  unknown.find("Settings") == std::string::npos,
                  "missing score has no threshold recommendation");
    const auto equal = describeNoNewAiResults(0.45f, 0.45f, 0);
    ok &= require(equal.find("below") == std::string::npos,
                  "equal score does not claim below-threshold");
    if (!ok) return 1;
    std::cout << checks << " AI status assertions passed\n";
    return 0;
}
