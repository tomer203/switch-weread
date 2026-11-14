#pragma once
#include <jansson.h>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace weread {
class ReportRejected : public std::runtime_error {
public:
    explicit ReportRejected(int value) : std::runtime_error("微信读书拒绝上报（" + std::to_string(value) + "）"), code(value) {}
    int code;
};
struct IReadingRemote {
    virtual ~IReadingRemote() = default;
    virtual std::string readingProgress(const std::string& book) = 0;
    virtual std::string prepareReport(const std::string& book, const std::string& cloud, int seconds, int64_t now, bool refresh) = 0;
    virtual void sendReport(const std::string& book, const std::string& payload) = 0;
};

// The file belongs to one account. Persist before POST; only a cloud readback consumes time.
class ReadingLedger {
public:
    explicit ReadingLedger(std::string path);
    void add(const std::map<std::string, int64_t>& milliseconds);
    int64_t pending(const std::string& book = "") const;
    bool awaitingConfirmation() const;
    std::vector<std::string> books() const;
    int ready(const std::string& book, int64_t now) const;
    void begin(const std::string& book, int seconds, int64_t baseline, int64_t now);
    void reject(const std::string& book);
    void reconcile(const std::string& book, int64_t cloudSeconds, int64_t now);
    int64_t nextReport(int64_t now) const;
private:
    void change(const std::function<void(json_t*)>& edit);
    std::string _path;
    std::unique_ptr<json_t, decltype(&json_decref)> _data{nullptr, json_decref};
    mutable std::mutex _mutex;
};
struct ISyncResult { int64_t retryMs = 60000; std::string error; };
ISyncResult syncReading(ReadingLedger& ledger, IReadingRemote& remote,
    const std::function<int64_t()>& now, const std::string& currentBook = "");
}
