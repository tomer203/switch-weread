#include "sync.hpp"
#include "reader.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <limits>
#include <sys/stat.h>

namespace weread {
using OwnedJson = std::unique_ptr<json_t, decltype(&json_decref)>;
static json_t* entry(json_t* root, const std::string& book) { return json_object_get(json_object_get(root, "books"), book.c_str()); }
static int64_t number(json_t* object, const char* key) { return json_integer_value(json_object_get(object, key)); }
static int64_t remaining(json_t* book) { return std::max<int64_t>(0, number(book, "millis") / 1000 - number(book, "confirmed")); }

ReadingLedger::ReadingLedger(std::string path) : _path(std::move(path)) {
    recoverFile(_path);
    struct stat info{};
    if (stat(_path.c_str(), &info) != 0) {
        if (errno != ENOENT) throw std::runtime_error("无法读取待同步时长");
        _data.reset(json_pack("{s:i,s:I,s:{}}", "version", 1, "lastReport", json_int_t(0), "books"));
        return;
    }
    if (info.st_size <= 0 || info.st_size > 4 * 1024 * 1024) throw std::runtime_error("时长记录损坏，原文件已保留");
    _data.reset(json_load_file(_path.c_str(), JSON_REJECT_DUPLICATES, nullptr));
    if (number(_data.get(), "version") != 1 || !json_is_integer(json_object_get(_data.get(), "lastReport")) ||
            number(_data.get(), "lastReport") < 0 || !json_is_object(json_object_get(_data.get(), "books")))
        throw std::runtime_error("时长记录格式无效，原文件已保留");
    const char* key; json_t* book;
    json_object_foreach(json_object_get(_data.get(), "books"), key, book) {
        if (!*key || !json_is_integer(json_object_get(book, "millis")) || !json_is_integer(json_object_get(book, "confirmed")) || number(book, "millis") < 0 ||
                number(book, "confirmed") < 0 || number(book, "confirmed") > number(book, "millis") / 1000)
            throw std::runtime_error("时长记录无效，原文件已保留");
        auto* attempt = json_object_get(book, "attempt");
        if (attempt && (!json_is_object(attempt) || number(attempt, "seconds") <= 0 || number(attempt, "seconds") > 60 ||
                number(attempt, "seconds") > remaining(book) || number(attempt, "baseline") < 0 || number(attempt, "sentAt") <= 0))
            throw std::runtime_error("待确认时长记录无效，原文件已保留");
    }
}
void ReadingLedger::change(const std::function<void(json_t*)>& edit) {
    OwnedJson next(json_deep_copy(_data.get()), json_decref);
    if (!next) throw std::runtime_error("无法保存阅读时长");
    edit(next.get());
    std::unique_ptr<char, decltype(&std::free)> text(json_dumps(next.get(), JSON_COMPACT), std::free);
    if (!text) throw std::runtime_error("无法编码阅读时长");
    saveFile(_path, text.get());
    _data.swap(next);
}
void ReadingLedger::add(const std::map<std::string, int64_t>& milliseconds) {
    if (milliseconds.empty()) return;
    std::lock_guard<std::mutex> lock(_mutex);
    change([&](json_t* data) {
        for (const auto& [id, delta] : milliseconds) {
            if (id.empty() || id.size() > 64 || delta < 0) throw std::runtime_error("阅读计时无效");
            auto* book = entry(data, id);
            if (!book) { book = json_pack("{s:I,s:I}", "millis", json_int_t(0), "confirmed", json_int_t(0)); json_object_set_new(json_object_get(data, "books"), id.c_str(), book); }
            if (number(book, "millis") > std::numeric_limits<int64_t>::max() - delta) throw std::runtime_error("阅读时长超出范围");
            json_object_set_new(book, "millis", json_integer(number(book, "millis") + delta));
        }
    });
}
int64_t ReadingLedger::pending(const std::string& id) const {
    std::lock_guard<std::mutex> lock(_mutex);
    if (!id.empty()) return remaining(entry(_data.get(), id));
    int64_t total = 0; const char* key; json_t* book;
    json_object_foreach(json_object_get(_data.get(), "books"), key, book) { (void)key; total += remaining(book); }
    return total;
}
std::vector<std::string> ReadingLedger::books() const {
    std::lock_guard<std::mutex> lock(_mutex);
    std::vector<std::string> result; const char* key; json_t* book;
    json_object_foreach(json_object_get(_data.get(), "books"), key, book) if (remaining(book)) result.emplace_back(key);
    return result;
}
bool ReadingLedger::awaitingConfirmation() const {
    std::lock_guard<std::mutex> lock(_mutex);
    const char* key; json_t* book;
    json_object_foreach(json_object_get(_data.get(), "books"), key, book) {
        (void)key; if (json_object_get(book, "attempt")) return true;
    }
    return false;
}
int64_t ReadingLedger::nextReport(int64_t now) const {
    std::lock_guard<std::mutex> lock(_mutex);
    const auto last = number(_data.get(), "lastReport");
    return !last || last > now ? 0 : std::max<int64_t>(0, last + 60000 - now);
}
int ReadingLedger::ready(const std::string& id, int64_t now) const {
    std::lock_guard<std::mutex> lock(_mutex);
    auto* book = entry(_data.get(), id);
    const auto last = number(_data.get(), "lastReport");
    if (json_object_get(book, "attempt") || (last && last <= now && now - last < 60000)) return 0;
    return static_cast<int>(std::min<int64_t>(60, remaining(book)));
}
void ReadingLedger::begin(const std::string& id, int seconds, int64_t baseline, int64_t now) {
    std::lock_guard<std::mutex> lock(_mutex);
    auto* book = entry(_data.get(), id);
    const auto last = number(_data.get(), "lastReport");
    if (seconds <= 0 || seconds > 60 || seconds > remaining(book) || baseline < 0 || now <= 0 || json_object_get(book, "attempt") ||
            (last && last <= now && now - last < 60000))
        throw std::runtime_error("时长仍待核对，已停止重复上报");
    change([&](json_t* data) {
        json_object_set_new(entry(data, id), "attempt", json_pack("{s:i,s:I,s:I,s:I}", "seconds", seconds,
            "baseline", json_int_t(baseline), "sentAt", json_int_t(now), "previousReport", json_int_t(number(data, "lastReport"))));
        json_object_set_new(data, "lastReport", json_integer(now));
    });
}
void ReadingLedger::reject(const std::string& id) {
    std::lock_guard<std::mutex> lock(_mutex);
    if (!json_object_get(entry(_data.get(), id), "attempt")) return;
    change([&](json_t* data) {
        auto* book = entry(data, id); auto* attempt = json_object_get(book, "attempt");
        if (number(data, "lastReport") == number(attempt, "sentAt"))
            json_object_set_new(data, "lastReport", json_integer(number(attempt, "previousReport")));
        json_object_del(book, "attempt");
    });
}
void ReadingLedger::reconcile(const std::string& id, int64_t cloud, int64_t now) {
    std::lock_guard<std::mutex> lock(_mutex);
    auto* attempt = json_object_get(entry(_data.get(), id), "attempt");
    if (!attempt || cloud < number(attempt, "baseline")) return;
    const auto credited = std::min(number(attempt, "seconds"), cloud - number(attempt, "baseline"));
    const auto sent = number(attempt, "sentAt");
    const bool settled = credited == number(attempt, "seconds") || (now >= sent && now - sent >= 300000);
    if (!settled && !credited && sent <= now) return;
    change([&](json_t* data) {
        auto* book = entry(data, id); auto* value = json_object_get(book, "attempt");
        json_object_set_new(book, "confirmed", json_integer(number(book, "confirmed") + credited));
        if (settled) json_object_del(book, "attempt");
        else {
            json_object_set_new(value, "seconds", json_integer(number(value, "seconds") - credited));
            json_object_set_new(value, "baseline", json_integer(cloud));
            if (sent > now) json_object_set_new(value, "sentAt", json_integer(now));
        }
    });
}
ISyncResult syncReading(ReadingLedger& ledger, IReadingRemote& remote, const std::function<int64_t()>& now, const std::string& currentBook) {
    ISyncResult result;
    auto books = ledger.books();
    const auto current = std::find(books.begin(), books.end(), currentBook);
    if (current != books.end()) std::rotate(books.begin(), current, current + 1);
    for (const auto& id : books) {
        try {
            const auto cloud = remote.readingProgress(id);
            OwnedJson parsed(json_loadb(cloud.data(), cloud.size(), JSON_REJECT_DUPLICATES, nullptr), json_decref);
            auto* value = json_object_get(json_object_get(parsed.get(), "book"), "readingTime");
            if (!json_is_integer(value) || json_integer_value(value) < 0) throw std::runtime_error("云端尚未返回阅读时长，记录已保留");
            const auto baseline = json_integer_value(value);
            ledger.reconcile(id, baseline, now());
            const auto seconds = ledger.ready(id, now());
            if (!seconds) continue;
            for (int retry = 0; retry < 2; ++retry) {
                const auto timestamp = now();
                const auto payload = remote.prepareReport(id, cloud, seconds, timestamp, retry != 0);
                ledger.begin(id, seconds, baseline, timestamp);
                try { remote.sendReport(id, payload); result.retryMs = 5000; break; }
                catch (const ReportRejected& error) {
                    ledger.reject(id);
                    if (error.code == -2054 && !retry) continue;
                    throw;
                }
            }
        } catch (const std::exception& error) { result.error = error.what(); }
    }
    const auto remaining = ledger.nextReport(now());
    if (remaining) result.retryMs = std::min(result.retryMs, std::max<int64_t>(1000, remaining));
    return result;
}
}
