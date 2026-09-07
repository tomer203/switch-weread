#include "settings.hpp"
#include <algorithm>
#include <utility>

namespace weread {
ISettings readSettings(json_t* root) {
    ISettings settings;
    auto* size = json_object_get(root, "fontSize");
    if (json_is_integer(size)) settings.fontSize = static_cast<int>(std::clamp<json_int_t>(json_integer_value(size), 24, 40));
    for (const auto& item : {std::pair{"dark", &settings.dark}, {"serif", &settings.serif},
            {"showProgress", &settings.showProgress}, {"showClock", &settings.showClock},
            {"showBattery", &settings.showBattery}, {"showHelp", &settings.showHelp}}) {
        auto* value = json_object_get(root, item.first);
        if (json_is_boolean(value)) *item.second = json_is_true(value);
    }
    return settings;
}
void writeSettings(json_t* root, const ISettings& settings) {
    json_object_set_new(root, "fontSize", json_integer(settings.fontSize));
    for (const auto& item : {std::pair{"dark", settings.dark}, {"serif", settings.serif},
            {"showProgress", settings.showProgress}, {"showClock", settings.showClock},
            {"showBattery", settings.showBattery}, {"showHelp", settings.showHelp}})
        json_object_set_new(root, item.first, json_boolean(item.second));
}
}
