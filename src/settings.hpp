#pragma once
#include <jansson.h>

namespace weread {
struct ISettings {
    int fontSize = 30;
    bool dark = false, serif = true;
    bool showProgress = true, showClock = true, showBattery = true, showHelp = true;
};
ISettings readSettings(json_t* root);
void writeSettings(json_t* root, const ISettings& settings);
}
