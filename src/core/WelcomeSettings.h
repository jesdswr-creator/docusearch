#pragma once
#include "WelcomePolicy.h"
#include <QSettings>

namespace DocuSearch {

// Called on startup with the user's own QSettings, fallback disabled,
// before the database is opened or default settings are written.
inline bool prepareWelcomeForProfile(QSettings& settings, bool existingDb) {
    const bool handled = settings.value("welcomeDone", false).toBool();
    const bool existingSettings = !settings.allKeys().isEmpty();
    const bool offer = shouldOfferFirstWelcome(handled, existingSettings, existingDb);
    if (!offer && !handled) {
        // Legacy users should stay suppressed even after deleting/resetting
        // their index or updating the application.
        settings.setValue("welcomeDone", true);
        settings.sync();
    }
    return offer;
}

inline bool markWelcomeHandled(QSettings& settings) {
    settings.setValue("welcomeDone", true);
    settings.sync();
    return settings.status() == QSettings::NoError;
}

} // namespace DocuSearch
