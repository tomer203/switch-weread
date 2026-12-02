#include "settings.hpp"
#include <algorithm>
#include <iterator>
#include <utility>
#include <string>

namespace weread {
namespace {
constexpr int kSideMargins[]{96, 64, 36};
}
int nextSideMargin(int current, bool backward) {
    int index = 0;
    for (size_t i = 0; i < std::size(kSideMargins); ++i) if (kSideMargins[i] == current) index = static_cast<int>(i);
    const int size = static_cast<int>(std::size(kSideMargins));
    return kSideMargins[(index + (backward ? size - 1 : 1)) % size];
}
ISettings readSettings(json_t* root) {
    ISettings settings;
    auto* size = json_object_get(root, "fontSize");
    if (json_is_integer(size)) settings.fontSize = static_cast<int>(std::clamp<json_int_t>(json_integer_value(size), 24, 40));
    for (const auto& item : {std::pair{"font", &settings.font}, {"background", &settings.background}}) {
        auto* value = json_object_get(root, item.first);
        if (json_is_integer(value)) *item.second = static_cast<int>(std::clamp<json_int_t>(json_integer_value(value), 0, item.first == std::string("font") ? 2 : 3));
    }
    auto* margin = json_object_get(root, "sideMargin");
    if (json_is_integer(margin)) {
        const int wanted = static_cast<int>(json_integer_value(margin));
        settings.sideMargin = std::find(std::begin(kSideMargins), std::end(kSideMargins), wanted) == std::end(kSideMargins) ? 96 : wanted;
    }
    if (json_is_integer(json_object_get(root, "autoPageSeconds"))) settings.autoPageSeconds = static_cast<int>(std::clamp<json_int_t>(json_integer_value(json_object_get(root, "autoPageSeconds")), 0, 120));
    if (json_is_integer(json_object_get(root, "sleepMinutes"))) settings.sleepMinutes = static_cast<int>(std::clamp<json_int_t>(json_integer_value(json_object_get(root, "sleepMinutes")), -1, 120));
    if (json_is_integer(json_object_get(root, "speechSpeed"))) settings.speechSpeed = static_cast<int>(std::clamp<json_int_t>(json_integer_value(json_object_get(root, "speechSpeed")), 50, 200));
    for (const auto& item : {std::pair{"dark", &settings.dark},
            {"showProgress", &settings.showProgress}, {"showClock", &settings.showClock},
            {"showBattery", &settings.showBattery}, {"showHelp", &settings.showHelp}, {"showPageNumbers", &settings.showPageNumbers}}) {
        auto* value = json_object_get(root, item.first);
        if (json_is_boolean(value)) *item.second = json_is_true(value);
    }
    return settings;
}
void writeSettings(json_t* root, const ISettings& settings) {
    json_object_set_new(root, "fontSize", json_integer(settings.fontSize));
    json_object_set_new(root, "font", json_integer(settings.font));
    json_object_set_new(root, "background", json_integer(settings.background));
    json_object_set_new(root, "sideMargin", json_integer(settings.sideMargin));
    json_object_del(root, "serif");
    json_object_set_new(root, "autoPageSeconds", json_integer(settings.autoPageSeconds));
    json_object_set_new(root, "sleepMinutes", json_integer(settings.sleepMinutes));
    json_object_set_new(root, "speechSpeed", json_integer(settings.speechSpeed));
    for (const auto& item : {std::pair{"dark", settings.dark},
            {"showProgress", settings.showProgress}, {"showClock", settings.showClock},
            {"showBattery", settings.showBattery}, {"showHelp", settings.showHelp}, {"showPageNumbers", settings.showPageNumbers}})
        json_object_set_new(root, item.first, json_boolean(item.second));
}
}
