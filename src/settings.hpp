#pragma once
#include <jansson.h>

namespace weread {
struct ISettings {
    int fontSize = 30, font = 0, background = 0;
    int autoPageSeconds = 0, speechSpeed = 100, sleepMinutes = 0;
    bool dark = false;
    bool showProgress = true, showClock = true, showBattery = true, showHelp = true;
    bool showPageNumbers = false;
};
ISettings readSettings(json_t* root);
void writeSettings(json_t* root, const ISettings& settings);
}
