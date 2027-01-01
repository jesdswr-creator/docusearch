#pragma once

namespace DocuSearch {

// Search availability is deliberately independent of background index work.
// ON means the model is available and semantic search is enabled, not that
// every document has an embedding or that every query uses AI.
enum class AiModelState { Loading, Ready, Unavailable };
enum class AiIndexActivity { Idle, Indexing, Rebuilding, Throttled, Paused };

struct AiStatusPresentation {
    const char* label;
    bool highlighted;
    bool switchEnabled;
    const char* explanation;
    const char* background;
};

constexpr AiStatusPresentation describeAiStatus(AiModelState model, bool enabled,
                                               AiIndexActivity activity) {
    if (model == AiModelState::Loading)
        return {"Loading", false, false, "AI model is loading. Keyword search remains available.", ""};
    if (model == AiModelState::Unavailable)
        return {"Unavailable", false, false, "AI model could not be initialized. Keyword search remains available.", ""};

    const char* background = "";
    switch (activity) {
    case AiIndexActivity::Idle:
        background = "No AI batch running now. Newly extracted documents are indexed in the background."; break;
    case AiIndexActivity::Indexing:
        background = "Building the AI index in the background."; break;
    case AiIndexActivity::Rebuilding:
        background = "Rebuilding the AI index. Coverage may temporarily decrease."; break;
    case AiIndexActivity::Throttled:
        background = "Background AI indexing is throttled under system load."; break;
    case AiIndexActivity::Paused:
        background = "Background AI indexing is paused under system load."; break;
    }
    return {enabled ? "ON" : "OFF", enabled, true,
            enabled
                ? "AI search is enabled, fully offline. Eligible searches also use locally indexed AI data; coverage grows as documents are embedded."
                : "AI search is disabled. Keyword search remains available; background AI indexing can still continue.",
            background};
}
} // namespace DocuSearch
