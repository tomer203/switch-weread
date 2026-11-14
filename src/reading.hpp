#pragma once

#include <cstdint>
#include <map>
#include <string>

namespace weread {
class ReadingLedger;

class ListeningTimer {
public:
    void start(int64_t now, int minutes, const std::string& chapter);
    bool expired(int64_t now, const std::string& chapter, bool chapterFinished = false) const;
private:
    int64_t _deadline = 0;
    bool _chapterOnly = false;
    std::string _chapter;
};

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
    void checkpoint(ReadingLedger& ledger);
    int64_t pendingSeconds(const std::string& book = "") const;
private:
    int64_t _last = 0, _interaction = 0;
    bool _active = false;
    std::string _book;
    std::map<std::string, int64_t> _milliseconds;
};

std::string makeReadReport(const std::string& html, const std::string& remoteProgress, const std::string& bookId,
    int seconds, int64_t timestampMs, int random, const std::string& userAgent, const std::string& readingToken);
void checkReadReceipt(const std::string& response);

}
