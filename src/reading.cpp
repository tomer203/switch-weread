#include "reading.hpp"
#include "protocol.hpp"

#include <jansson.h>
#include <mbedtls/sha256.h>

#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <iomanip>
#include <memory>
#include <sstream>
#include <stdexcept>

namespace weread {

void ListeningTimer::start(int64_t now, int minutes, const std::string& chapter) {
    _deadline = minutes > 0 ? now + int64_t(minutes) * 60000 : 0;
    _chapterOnly = minutes == -1; _chapter = chapter;
}
bool ListeningTimer::expired(int64_t now, const std::string& chapter, bool chapterFinished) const {
    return (_deadline && now >= _deadline) || (_chapterOnly && (chapterFinished || chapter != _chapter));
}

bool AutoPageTimer::tick(int64_t now, int seconds, bool active, bool interaction, const std::string& page) {
    const bool reset = !active || seconds <= 0 || interaction || _page != page || now < _last || now - _last > 2000;
    _last = now; _page = page;
    if (reset || !_deadline) { _deadline = active && seconds > 0 ? now + int64_t(seconds) * 1000 : 0; return false; }
    if (now < _deadline) return false;
    _deadline = now + int64_t(seconds) * 1000;
    return true;
}

void ReadingTime::tick(int64_t now, const std::string& book, bool active, bool interaction) {
    const auto delta = now - _last;
    // A suspended or stalled render loop is not evidence of reading.
    if (_active && active && book == _book && delta > 0 && delta <= 2000)
        _milliseconds[book] += std::clamp(_interaction + 120000 - _last, int64_t(0), delta);
    if (!_active || !active || book != _book || interaction || delta > 2000 || delta < 0) _interaction = now;
    _last = now;
    _book = book;
    _active = active && !book.empty();
}

void ReadingTime::pause() { _active = false; }

std::map<std::string, int> ReadingTime::take() {
    std::map<std::string, int> result;
    for (auto& [book, ms] : _milliseconds) {
        const auto seconds = static_cast<int>(std::min<int64_t>(120, ms / 1000));
        if (seconds) { result[book] = seconds; ms -= seconds * 1000; }
    }
    return result;
}

using OwnedJson = std::unique_ptr<json_t, decltype(&json_decref)>;

static std::string field(json_t* object, const char* key) {
    const auto* value = json_object_get(object, key);
    const auto* text = json_string_value(value);
    if (!text || !*text || json_string_length(value) > 4096 || std::string(text).size() != json_string_length(value))
        throw std::runtime_error(std::string("时长上报缺少有效字段：") + key);
    return text;
}

std::string makeReadReport(const std::string& html, const std::string& remoteProgress, const std::string& bookId,
        int seconds, int64_t timestampMs, int random, const std::string& userAgent) {
    if (seconds <= 0 || seconds > 120 || timestampMs <= 0 || random < 0 || random > 999)
        throw std::runtime_error("阅读计时参数无效");
    const std::string marker = "window.__INITIAL_STATE__=";
    const auto start = html.find(marker);
    const auto end = html.find(";(function", start);
    if (start == std::string::npos || end == std::string::npos || end - start > 8 * 1024 * 1024)
        throw std::runtime_error("无法获取阅读会话，请重新登录");
    const auto offset = start + marker.size();
    OwnedJson state(json_loadb(html.data() + offset, end - offset, JSON_REJECT_DUPLICATES, nullptr), json_decref);
    auto* reader = json_object_get(state.get(), "reader");
    if (field(json_object_get(reader, "bookInfo"), "bookId") != bookId)
        throw std::runtime_error("阅读会话的书籍不匹配");
    const auto token = field(reader, "token");
    const auto ps = field(reader, "psvts");
    const auto ct = timestampMs / 1000;
    auto* pcValue = json_object_get(reader, "pclts");
    const char* pcText = json_string_value(pcValue);
    const auto pc = pcText && *pcText && std::string(pcText) != "0" ? field(reader, "pclts") : encodeId(std::to_string(ct));

    OwnedJson payload(json_object(), json_decref);
    OwnedJson cloud(json_loadb(remoteProgress.data(), remoteProgress.size(), JSON_REJECT_DUPLICATES, nullptr), json_decref);
    auto* progress = json_object_get(cloud.get(), "book");
    if (!json_is_object(progress) || json_integer_value(json_object_get(cloud.get(), "errCode")))
        throw std::runtime_error("无法确认云端阅读位置，已跳过时长上报");
    // Time-only sync: preserve the server's position. Native reflow offsets are not web offsets.
    for (const auto& [source, target] : std::map<std::string, std::string>{{"chapterIdx", "ci"}, {"chapterOffset", "co"}, {"progress", "pr"}}) {
        auto* value = json_object_get(progress, source.c_str());
        if (value && (!json_is_number(value) || json_number_value(value) < 0 ||
                json_number_value(value) > (target == "pr" ? 100 : 2147483647)))
            throw std::runtime_error("云端阅读位置无效");
        if (value && json_is_real(value) && std::floor(json_real_value(value)) == json_real_value(value))
            json_object_set_new(payload.get(), target.c_str(), json_integer(static_cast<json_int_t>(json_real_value(value))));
        else if (value) json_object_set(payload.get(), target.c_str(), value);
        else json_object_set_new(payload.get(), target.c_str(), json_integer(0));
    }
    auto* chapter = json_object_get(progress, "chapterUid");
    if (chapter && (!json_is_integer(chapter) || json_integer_value(chapter) < 0))
        throw std::runtime_error("云端章节标识无效");
    const auto chapterId = std::to_string(json_integer_value(chapter));
    const char* summary = json_string_value(json_object_get(progress, "summary"));
    json_object_set_new(payload.get(), "sm", json_string(summary ? summary : ""));

    uint32_t hash = 0;
    for (unsigned char c : userAgent) hash = (131 * hash + c) & 0x7fffffff;
    std::istringstream words(userAgent);
    std::string word, prefix;
    while (prefix.size() < 12 && words >> word) prefix += std::to_string(word.size() % 10);
    const auto proof = std::to_string(timestampMs) + std::to_string(random) + token;
    unsigned char digest[32];
    if (mbedtls_sha256_ret(reinterpret_cast<const unsigned char*>(proof.data()), proof.size(), digest, 0))
        throw std::runtime_error("无法生成阅读会话签名");
    std::ostringstream sg;
    for (unsigned char c : digest) sg << std::hex << std::setw(2) << std::setfill('0') << static_cast<unsigned>(c);
    for (const auto& [key, value] : std::map<std::string, std::string>{
            {"appId", "wb" + prefix + "h" + std::to_string(hash)}, {"b", encodeId(bookId)},
            {"c", encodeId(chapterId)}, {"ps", ps}, {"pc", pc}, {"sg", sg.str()}})
        json_object_set_new(payload.get(), key.c_str(), json_string(value.c_str()));
    for (const auto& [key, value] : std::map<std::string, int64_t>{{"rt", seconds}, {"ts", timestampMs}, {"rn", random}, {"ct", ct}})
        json_object_set_new(payload.get(), key.c_str(), json_integer(value));
    std::map<std::string, std::string> fields;
    const char* key;
    json_t* value;
    json_object_foreach(payload.get(), key, value) {
        if (json_is_string(value)) fields[key] = json_string_value(value);
        else {
            std::unique_ptr<char, decltype(&std::free)> number(json_dumps(value, JSON_ENCODE_ANY), std::free);
            if (!number) throw std::runtime_error("无法编码阅读时长");
            fields[key] = number.get();
        }
    }
    json_object_set_new(payload.get(), "s", json_string(sign(fields).c_str()));
    std::unique_ptr<char, decltype(&std::free)> output(json_dumps(payload.get(), JSON_COMPACT), std::free);
    if (!output) throw std::runtime_error("无法编码阅读时长");
    return output.get();
}

void checkReadReceipt(const std::string& response) {
    OwnedJson body(json_loadb(response.data(), response.size(), JSON_REJECT_DUPLICATES, nullptr), json_decref);
    auto* error = json_object_get(body.get(), "errCode");
    if (error && !json_is_integer(error)) throw std::runtime_error("时长上报响应无效");
    const auto code = json_integer_value(error);
    if (code) throw std::runtime_error("阅读时长被拒绝 (" + std::to_string(code) + ")");
    auto* sync = json_object_get(body.get(), "synckey");
    auto* success = json_object_get(body.get(), "succ");
    if (success && json_integer_value(success) != 1) throw std::runtime_error("时长上报未成功");
    if (json_integer_value(json_object_get(body.get(), "succ")) != 1 && !(json_is_integer(sync) && json_integer_value(sync) > 0))
        throw std::runtime_error("微信读书未确认时长上报");
}

}
