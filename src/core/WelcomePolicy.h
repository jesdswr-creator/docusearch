#pragma once

namespace DocuSearch {

// Evaluate before creating/opening the index or writing initial settings.
// An existing per-user settings file or database means this is an upgrade
// or a returning user, even if an older version never recorded welcomeDone.
constexpr bool shouldOfferFirstWelcome(bool alreadyHandled,
                                       bool hasExistingUserSettings,
                                       bool existingDatabase) {
    return !alreadyHandled && !hasExistingUserSettings && !existingDatabase;
}

// A stale settings snapshot must never unset a previously handled welcome.
constexpr bool retainWelcomeHandled(bool persisted, bool incoming) {
    return persisted || incoming;
}

} // namespace DocuSearch
