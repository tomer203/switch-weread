#include "settings.hpp"
#include <cassert>
#include <limits>

int main() {
    auto* root = json_loads(R"({"books":{"book":{"offset":42}},"fontSize":32,"dark":true})",0,nullptr);
    auto settings = weread::readSettings(root);
    assert(settings.fontSize == 32 && settings.dark && settings.font == 0 && settings.showProgress);
    assert(settings.sideMargin == 96); // Fresh installs keep the original text area.
    assert(!settings.showPageNumbers); // Fresh installs default to whole-book percentage.
    settings.fontSize = 38;
    settings.sideMargin = 36;
    settings.font = 1; settings.background = 2; settings.showProgress = false; settings.showClock = false;
    settings.showBattery = false; settings.showHelp = false;
    settings.sleepMinutes = -1; settings.autoPageSeconds = 30; settings.speechSpeed = 125;
    settings.showPageNumbers = true;
    weread::writeSettings(root,settings);
    auto loaded = weread::readSettings(root);
    assert(loaded.sleepMinutes == -1);
    assert(loaded.showPageNumbers);
    assert(loaded.fontSize == 38 && loaded.autoPageSeconds == 30 && loaded.speechSpeed == 125);
    assert(loaded.sideMargin == 36);
    assert(loaded.font == 1 && loaded.background == 2 && !loaded.showProgress && !loaded.showClock && !loaded.showBattery && !loaded.showHelp);
    assert(json_integer_value(json_object_get(json_object_get(json_object_get(root,"books"),"book"),"offset")) == 42);
    json_object_set_new(root,"fontSize",json_integer(std::numeric_limits<json_int_t>::max()));
    json_object_set_new(root,"showClock",json_string("false"));
    json_object_set_new(root,"autoPageSeconds",json_integer(-1));
    json_object_set_new(root,"speechSpeed",json_integer(999));
    json_object_set_new(root,"sideMargin",json_integer(50));
    loaded = weread::readSettings(root);
    assert(loaded.autoPageSeconds == 0 && loaded.speechSpeed == 200);
    assert(loaded.sideMargin == 96); // Off-preset margins fall back to the standard text area.
    assert(weread::nextSideMargin(96,false)==64 && weread::nextSideMargin(36,false)==96 && weread::nextSideMargin(96,true)==36);
    assert(loaded.fontSize == 40 && loaded.showClock);
    json_decref(root);
}
