#pragma once
#include <jansson.h>

namespace weread {
struct ISettings {
    int fontSize = 30, font = 0, background = 0, sideMargin = 96;
    int autoPageSeconds = 0, speechSpeed = 100, sleepMinutes = 0;
    bool dark = false;
    bool showProgress = true, showClock = true, showBattery = true, showHelp = true;
    bool showPageNumbers = false;
};
ISettings readSettings(json_t* root);
void writeSettings(json_t* root, const ISettings& settings);
// Preset reader side margins in pixels; the reader text area is 1280 - 2 * margin wide.
int nextSideMargin(int current, bool backward);
}
