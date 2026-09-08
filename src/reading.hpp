#pragma once

#include <cstdint>
#include <map>
#include <string>

namespace weread {

class AutoPageTimer {
public:
    bool tick(int64_t now, int seconds, bool active, bool interaction, const std::string& page);
private:
    int64_t _last = 0, _deadline = 0;
    std::string _page;
};

class ReadingTime {
public:
    void tick(int64_t nowMs, const std::string& bookId, bool active, bool interaction);
    void pause();
    std::map<std::string, int> take();
private:
    int64_t _last = 0, _interaction = 0;
    bool _active = false;
    std::string _book;
    std::map<std::string, int64_t> _milliseconds;
};

std::string makeReadReport(const std::string& html, const std::string& remoteProgress, const std::string& bookId,
    int seconds, int64_t timestampMs, int random, const std::string& userAgent);
void checkReadReceipt(const std::string& response);

}
