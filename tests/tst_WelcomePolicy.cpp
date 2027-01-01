#include "../src/core/WelcomePolicy.h"
#include <iostream>

int main() {
    int checks = 0;
    for (bool handled : {false, true})
        for (bool existingSettings : {false, true})
            for (bool existingDb : {false, true}) {
                ++checks;
                if (DocuSearch::shouldOfferFirstWelcome(handled, existingSettings, existingDb)
                    != (!handled && !existingSettings && !existingDb)) return 1;
            }
    for (bool persisted : {false, true})
        for (bool incoming : {false, true}) {
            ++checks;
            if (DocuSearch::retainWelcomeHandled(persisted, incoming) != (persisted || incoming)) return 1;
        }
    std::cout << checks << " welcome policy assertions passed\n";
    return 0;
}
