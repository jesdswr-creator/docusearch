#pragma once

#include <cmath>
#include <string>

namespace DocuSearch {

// Present only the reason supported by this search's observed diagnostics.
// The scan can be bounded; the best similarity is not necessarily the
// closest among every document in the index.
inline std::string describeNoNewAiResults(float best, float threshold,
                                         int lexicalRejected) {
    const bool observed = std::isfinite(best) && best >= 0.0f;
    const auto percent = [](float value) {
        return std::to_string(std::lround(value * 100.0f)) + "%";
    };
    std::string result = "<b>No additional AI results.</b> ";
    if (lexicalRejected > 0) {
        result += std::to_string(lexicalRejected);
        result += lexicalRejected == 1 ? " AI candidate was" : " AI candidates were";
        result += " omitted because too few of your search words were present. ";
        if (observed)
            result += "Highest observed similarity: " + percent(best) +
                      " (similarity threshold: " + percent(threshold) + "). ";
        return result + "Keyword results are unchanged.";
    }
    if (!observed)
        return result + "No comparable similarity score was recorded. Keyword results are unchanged.";
    if (best < threshold) {
        return result + "Highest observed similarity: " + percent(best) +
            ", below the " + percent(threshold) + " similarity threshold (rounded). "
            "You can adjust this threshold in Settings &gt; AI Search; "
            "weaker scores must still pass the other relevance safeguards.";
    }
    return result + "Highest observed similarity: " + percent(best) +
        " (similarity threshold: " + percent(threshold) + "). "
        "Meeting the similarity threshold alone does not guarantee an additional "
        "result; other relevance and result limits also apply. Keyword results are unchanged.";
}

} // namespace DocuSearch
