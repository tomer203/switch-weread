#include "settings.hpp"
#include <cassert>
#include <limits>

int main() {
    auto* root = json_loads(R"({"books":{"book":{"offset":42}},"fontSize":32,"dark":true})",0,nullptr);
    auto settings = weread::readSettings(root);
    assert(settings.fontSize == 32 && settings.dark && settings.serif && settings.showProgress);
    settings.serif = false; settings.showProgress = false; settings.showClock = false;
    settings.showBattery = false; settings.showHelp = false;
    weread::writeSettings(root,settings);
    auto loaded = weread::readSettings(root);
    assert(!loaded.serif && !loaded.showProgress && !loaded.showClock && !loaded.showBattery && !loaded.showHelp);
    assert(json_integer_value(json_object_get(json_object_get(json_object_get(root,"books"),"book"),"offset")) == 42);
    json_object_set_new(root,"fontSize",json_integer(std::numeric_limits<json_int_t>::max()));
    json_object_set_new(root,"showClock",json_string("false"));
    loaded = weread::readSettings(root);
    assert(loaded.fontSize == 40 && loaded.showClock);
    json_decref(root);
}
