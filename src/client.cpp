#include "client.hpp"
#include "protocol.hpp"
#include "reader.hpp"
#include "reading.hpp"
#include "shelf.hpp"

#include <algorithm>
#include <cstdlib>
#include <chrono>
#include <ctime>
#include <limits>
#include <map>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace weread {

// ponytail: serialize authenticated requests across reading and reporting clients.
// A shared cookie store with per-request snapshots can restore parallelism if needed.
static std::recursive_mutex sessionMutex;

static constexpr const char* UserAgent = "SwitchWeRead/0.6.1";

static std::string stringField(json_t* object, const char* key) {
    const char* value = json_string_value(json_object_get(object, key));
    if (!value || !*value) throw std::runtime_error(std::string("接口缺少字段：") + key);
    return value;
}

static std::string serialize(json_t* value) {
    std::unique_ptr<char, decltype(&std::free)> text(json_dumps(value, JSON_COMPACT), std::free);
    if (!text) throw std::runtime_error("无法编码请求");
    return text.get();
}

static void checkError(json_t* value) {
    const auto code = json_integer_value(json_object_get(value, "errCode"));
    if (code) {
        const char* message = json_string_value(json_object_get(value, "errMsg"));
        throw std::runtime_error(std::string(message ? message : "微信读书请求失败") + " (" + std::to_string(code) + ")");
    }
}

Client::Client(std::string cookiePath) : _curl(curl_easy_init()), _cookiePath(std::move(cookiePath)) {
    if (!_curl) throw std::runtime_error("网络初始化失败");
    curl_easy_setopt(_curl, CURLOPT_USERAGENT, UserAgent);
    curl_easy_setopt(_curl, CURLOPT_REFERER, "https://weread.qq.com/");
    curl_easy_setopt(_curl, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(_curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(_curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(_curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(_curl, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(_curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(_curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(_curl, CURLOPT_XFERINFODATA, &_cancelled);
    curl_easy_setopt(_curl, CURLOPT_XFERINFOFUNCTION,
        +[](void* state, curl_off_t, curl_off_t, curl_off_t, curl_off_t) -> int {
            return static_cast<std::atomic<bool>*>(state)->load() ? 1 : 0;
        });
}

Client::~Client() { curl_easy_cleanup(_curl); }
void Client::cancel() { _cancelled = true; }

std::string Client::request(const std::string& path, const std::string& body, bool post, bool longPoll, long timeout, bool allowRenewal) {
    std::lock_guard<std::recursive_mutex> lock(sessionMutex);
    if (_cancelled) throw std::runtime_error("请求已取消");
    // Another Client may have renewed the session since this handle was created.
    recoverFile(_cookiePath);
    reloadSessionCookies(_curl, _cookiePath);
    const auto before = cookies();
    const std::string url = "https://weread.qq.com" + path;
    std::string response;
    curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, "Content-Type: application/json");
    headers = curl_slist_append(headers, "Origin: https://weread.qq.com");
    std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> ownedHeaders(headers, curl_slist_free_all);
    curl_easy_setopt(_curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(_curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(_curl, CURLOPT_TIMEOUT, longPoll ? 65L : timeout);
    curl_easy_setopt(_curl, CURLOPT_POSTFIELDS, post ? body.c_str() : nullptr);
    curl_easy_setopt(_curl, CURLOPT_POSTFIELDSIZE, post ? static_cast<long>(body.size()) : 0L);
    if (!post) curl_easy_setopt(_curl, CURLOPT_HTTPGET, 1L);
    curl_easy_setopt(_curl, CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(_curl, CURLOPT_WRITEFUNCTION, +[](char* data, size_t size, size_t count, void* out) -> size_t {
        auto& text = *static_cast<std::string*>(out);
        if (size && count > (8 * 1024 * 1024 - text.size()) / size) return 0;
        const auto bytes = size * count;
        try { text.append(data, bytes); } catch (...) { return 0; }
        return bytes;
    });
    const auto result = curl_easy_perform(_curl);
    const auto after = cookies();
    if (after != before) saveFile(_cookiePath, after);
    if (longPoll && result == CURLE_OPERATION_TIMEDOUT && response.empty()) return "{}";
    if (result != CURLE_OK) throw std::runtime_error(std::string("网络请求失败：") + curl_easy_strerror(result));
    long status = 0;
    curl_easy_getinfo(_curl, CURLINFO_RESPONSE_CODE, &status);
    if (allowRenewal && before.find("\twr_rt\t") != std::string::npos && path.rfind("/web/", 0) == 0 && path != "/web/login/renewal" && needsSessionRenewal(status, response)) {
        Json payload(json_pack("{s:s,s:b}", "rq", percentEncode(path).c_str(), "ql", 0), json_decref);
        const auto renewed = request("/web/login/renewal", serialize(payload.get()), true, false, 15, false);
        Json receipt(json_loadb(renewed.data(), renewed.size(), JSON_REJECT_DUPLICATES, nullptr), json_decref);
        if (json_integer_value(json_object_get(receipt.get(), "succ")) != 1)
            throw std::runtime_error("登录状态已失效，请重新扫码登录");
        return request(path, body, post, longPoll, timeout, false);
    }
    if (status < 200 || status >= 300) throw std::runtime_error("微信读书返回 HTTP " + std::to_string(status));
    return response;
}

Json Client::jsonRequest(const std::string& path, const std::string& body, bool post, bool longPoll) {
    const auto text = request(path, body, post, longPoll);
    Json result(json_loadb(text.data(), text.size(), JSON_REJECT_DUPLICATES, nullptr), json_decref);
    if (!result || !json_is_object(result.get())) throw std::runtime_error("微信读书返回了无法识别的数据");
    checkError(result.get());
    return result;
}

std::string Client::cookies() const {
    curl_slist* list = nullptr;
    if (curl_easy_getinfo(_curl, CURLINFO_COOKIELIST, &list) != CURLE_OK)
        throw std::runtime_error("无法保存登录状态");
    std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> cookies(list, curl_slist_free_all);
    std::string text = "# Netscape HTTP Cookie File\n";
    for (auto* item = list; item; item = item->next) text += std::string(item->data) + '\n';
    return text;
}

void Client::saveCookies() {
    std::lock_guard<std::recursive_mutex> lock(sessionMutex);
    saveFile(_cookiePath, cookies());
}

std::string Client::beginLogin() {
    auto response = jsonRequest("/api/auth/getLoginUid");
    const auto uid = stringField(response.get(), "uid");
    if (uid.size() > 128 || uid.find_first_not_of("0123456789abcdefABCDEF-") != std::string::npos)
        throw std::runtime_error("登录二维码标识无效");
    return uid;
}

LoginState Client::pollLogin(const std::string& uid, const std::string& otp) {
    std::lock_guard<std::recursive_mutex> lock(sessionMutex);
    if (!otp.empty() && (otp.size() != 4 || otp.find_first_not_of("0123456789") != std::string::npos))
        throw std::runtime_error("请输入四位数字验证码");
    auto response = jsonRequest("/api/auth/getLoginInfo?uid=" + percentEncode(uid) + "&otp=" + percentEncode(otp), "", false, true);
    const auto result = parseLogin(response.get());
    if (result.state != LoginState::Complete) return result.state;
    const auto expires = std::to_string(std::time(nullptr) + 365LL * 24 * 60 * 60);
    for (const auto& [name, value] : std::map<std::string, std::string>{{"wr_vid", result.vid}, {"wr_skey", result.token}}) {
        const auto cookie = ".weread.qq.com\tTRUE\t/\tTRUE\t" + expires + "\t" + name + "\t" + value;
        if (curl_easy_setopt(_curl, CURLOPT_COOKIELIST, cookie.c_str()) != CURLE_OK)
            throw std::runtime_error("无法保存登录凭据");
    }
    saveCookies();
    return LoginState::Complete;
}

void Client::logout() {
    std::lock_guard<std::recursive_mutex> lock(sessionMutex);
    if (curl_easy_setopt(_curl, CURLOPT_COOKIELIST, "ALL") != CURLE_OK)
        throw std::runtime_error("退出登录失败");
    saveCookies();
}

std::string Client::accountId() {
    std::lock_guard<std::recursive_mutex> lock(sessionMutex);
    recoverFile(_cookiePath);
    reloadSessionCookies(_curl, _cookiePath);
    std::istringstream lines(cookies()); std::string line;
    while (std::getline(lines, line)) {
        const auto key = line.find("\twr_vid\t");
        if (key != std::string::npos) {
            const auto id = line.substr(key + 8);
            if (!id.empty() && id.size() <= 64 && id.find_first_not_of("0123456789") == std::string::npos) return id;
        }
    }
    return "";
}
std::string Client::readingProgress(const std::string& bookId) {
    return serialize(jsonRequest("/web/book/getProgress?bookId=" + percentEncode(bookId)).get());
}
std::string Client::prepareReport(const std::string& bookId, const std::string& cloud, int seconds, int64_t timestamp, bool refresh) {
    const auto path = "/web/reader/" + encodeId(bookId);
    if (refresh) _readingToken.clear();
    if (!_readingSessions.count(bookId)) {
        if (_readingSessions.size() >= 3) _readingSessions.clear();
        _readingSessions[bookId] = request(path, "", false, false, 10);
    }
    if (_readingToken.empty()) _readingToken = stringField(jsonRequest("/web/getConfig").get(), "token");
    return makeReadReport(_readingSessions.at(bookId), cloud, bookId, seconds, timestamp, static_cast<int>(timestamp % 1000), UserAgent, _readingToken);
}
void Client::sendReport(const std::string& bookId, const std::string& payload) {
    const auto path = "/web/reader/" + encodeId(bookId);
    const auto referer = "https://weread.qq.com" + path;
    curl_easy_setopt(_curl, CURLOPT_REFERER, referer.c_str());
    checkReadReceipt(request("/web/book/read", payload, true, false, 10));
}

std::vector<IBook> Client::shelf() {
    auto response = jsonRequest("/web/shelf/sync?synckeys=0&teenmode=0&album=1");
    json_t* books = json_object_get(response.get(), "books");
    if (!json_is_array(books)) throw std::runtime_error("书架接口格式已变化");
    std::vector<IBook> result;
    for (size_t i = 0; i < json_array_size(books); ++i) {
        auto* book = json_array_get(books, i);
        auto id = stringField(book, "bookId");
        // Article collections and audio entries are not reflowable ebooks.
        if (id.size() > 32 || id.find_first_not_of("0123456789") != std::string::npos) continue;
        const char* author = json_string_value(json_object_get(book, "author"));
        const char* cover = json_string_value(json_object_get(book, "cover"));

        result.push_back({id, stringField(book, "title"), author ? author : "", cover ? cover : "",
            json_integer_value(json_object_get(book, "readUpdateTime")),
            json_integer_value(json_object_get(book, "finishReading")) == 1 ? 100 : -1});
    }
    updateShelfProgress(result, json_object_get(response.get(), "bookProgress"));
    return result;
}

std::vector<IHighlight> Client::highlights(const std::string& bookId) {
    const auto referer = "https://weread.qq.com/web/reader/" + encodeId(bookId);
    curl_easy_setopt(_curl, CURLOPT_REFERER, referer.c_str());
    auto response = jsonRequest("/web/book/bookmarklist?bookId=" + percentEncode(bookId));
    auto* items = json_object_get(response.get(), "updated");
    if (!json_is_array(items)) throw std::runtime_error("云端划线格式无效");
    return parseHighlights(items, false);
}

std::vector<IChapter> Client::chapters(const std::string& bookId) {
    encodeId(bookId);
    Json input(json_pack("{s:[s]}", "bookIds", bookId.c_str()), json_decref);
    auto response = jsonRequest("/web/book/chapterInfos", serialize(input.get()), true);
    auto* books = json_object_get(response.get(), "data");
    if (!json_is_array(books)) throw std::runtime_error("目录接口格式已变化");
    for (size_t i = 0; i < json_array_size(books); ++i) {
        auto* book = json_array_get(books, i);
        if (stringField(book, "bookId") != bookId) continue;
        auto* chapters = json_object_get(book, "updated");
        if (!json_is_array(chapters)) throw std::runtime_error("目录列表无效");
        std::vector<IChapter> result;
        for (size_t j = 0; j < json_array_size(chapters); ++j) {
            auto* chapter = json_array_get(chapters, j);
            const auto uid = json_integer_value(json_object_get(chapter, "chapterUid"));
            if (uid <= 0 || uid > std::numeric_limits<int>::max()) throw std::runtime_error("章节标识无效");
            const char* resources = json_string_value(json_object_get(chapter, "tar"));
            result.push_back({static_cast<int>(uid), stringField(chapter, "title"), resources ? resources : "",
                std::max<json_int_t>(1, json_integer_value(json_object_get(chapter, "wordCount")))});
        }
        return result;
    }
    throw std::runtime_error("未找到这本书的目录");
}

std::string Client::piece(const std::string& bookId, int chapterUid, const char* suffix, int st, const std::string& ps) {
    const int random = std::rand() % 10000;
    auto timestamp = std::time(nullptr);
    if (encodeId(std::to_string(timestamp)) == ps) ++timestamp;
    std::map<std::string, std::string> fields = {
        {"b", encodeId(bookId)}, {"c", encodeId(std::to_string(chapterUid))},
        {"r", std::to_string(random * random)}, {"st", std::to_string(st)},
        {"ct", std::to_string(timestamp)},
        {"ps", ps}, {"pc", encodeId(std::to_string(timestamp))}, {"sc", "1"}, {"prevChapter", "false"}
    };
    Json payload(json_object(), json_decref);
    for (const auto& [key, value] : fields) {
        const bool number = key == "r" || key == "st" || key == "ct" || key == "sc";
        json_object_set_new(payload.get(), key.c_str(), key == "prevChapter" ? json_false() : number ? json_integer(std::stoll(value)) : json_string(value.c_str()));
    }
    json_object_set_new(payload.get(), "s", json_string(sign(fields).c_str()));
    const auto text = request(std::string("/web/book/chapter/") + suffix, serialize(payload.get()), true);
    if (!text.empty() && text.front() == '{') {
        Json error(json_loadb(text.data(), text.size(), 0, nullptr), json_decref);
        if (error) checkError(error.get());
        throw std::runtime_error("无法获取章节，请检查登录状态和本书阅读权限");
    }
    return verifyPiece(text);
}

IDocument Client::chapter(const std::string& bookId, const IChapter& chapter) {
    const int chapterUid = chapter.uid;
    encodeId(bookId);
    if (chapterUid <= 0) throw std::runtime_error("章节标识无效");
    if (!_bookFormats.count(bookId)) {
        const auto info = jsonRequest("/web/book/info?bookId=" + percentEncode(bookId));
        if (_bookFormats.size() >= 16) _bookFormats.clear();
        _bookFormats[bookId] = stringField(info.get(), "format");
    }
    const auto format = _bookFormats.at(bookId);
    const auto html = request("/web/reader/" + encodeId(bookId) + "k" + encodeId(std::to_string(chapterUid)), "", false);
    const std::string marker = "window.__INITIAL_STATE__=";
    const auto start = html.find(marker), end = html.find(";(function", start);
    if (start == std::string::npos || end == std::string::npos) throw std::runtime_error("无法获取章节会话");
    const auto offset = start + marker.size();
    Json state(json_loadb(html.data() + offset, end - offset, JSON_REJECT_DUPLICATES, nullptr), json_decref);
    const auto ps = stringField(json_object_get(state.get(), "reader"), "psvts");
    std::string encoded;
    if (format == "epub") {
        for (const char* suffix : {"e_0", "e_1", "e_3"}) encoded += piece(bookId, chapterUid, suffix, 0, ps);
    } else if (format == "txt") {
        encoded = piece(bookId, chapterUid, "t_0", 0, ps);
        encoded += piece(bookId, chapterUid, "t_1", 0, ps);
    } else {
        throw std::runtime_error("暂时只支持 EPUB 和 TXT 正文，尚不支持 PDF、漫画和听书");
    }
    const auto decoded = decodeChapter(encoded);
    std::string css, warning;
    if (format == "epub") {
        try { css = decodeChapter(piece(bookId, chapterUid, "e_2", 1, ps)); }
        catch (const std::exception& error) { warning = std::string("本章样式未完整加载：") + error.what(); }
    }
    auto document = parseDocument(decoded, css, format == "epub");
    document.warning = warning;
    const bool hasImages = std::any_of(document.blocks.begin(), document.blocks.end(), [](const IBlock& b) { return !b.image.empty(); });
    if (hasImages && !chapter.resources.empty()) {
        try { document.images = unpackImages(asset(chapter.resources, &_cancelled, _cookiePath)); }
        catch (const std::exception&) { /* Resolve each referenced image directly if the resource package is unavailable. */ }
    }
    size_t total = 0;
    for (const auto& [key, bytes] : document.images) { (void)key; total += bytes.size(); }
    for (const auto& block : document.blocks) {
        if (_cancelled) throw std::runtime_error("请求已取消");
        if (block.image.empty()) continue;
        const auto name = resourceName(block.image);
        if (document.images.count(name)) continue;
        try {
            auto bytes = asset(block.image, &_cancelled, _cookiePath);
            if (total + bytes.size() > 32 * 1024 * 1024) throw std::runtime_error("图片内存限制");
            total += bytes.size(); document.images.emplace(name, std::move(bytes));
        } catch (const std::exception& error) {
            document.warning = document.warning.empty() ? std::string("本章图片未加载：") + error.what() : document.warning;
        }
    }
    return document;
}

std::string Client::asset(const std::string& source, const std::atomic<bool>* cancel, const std::string& cookiePath) {
    const auto checkedUrl = [](std::string url) {
        if (url.rfind("//", 0) == 0) url = "https:" + url;
        if (url.rfind("http://", 0) == 0) url.replace(0, 7, "https://");
        if (url.rfind("https://", 0) != 0) throw std::runtime_error("图片地址不受支持");
        const auto end = url.find_first_of("/?#", 8);
        const auto host = url.substr(8, end == std::string::npos ? end : end - 8);
        if (url.find('\0') != std::string::npos ||
            !(host == "weread.qq.com" || host == "cdn.weread.qq.com" || host == "res.weread.qq.com" ||
              host == "wfqqreader-1252317822.image.myqcloud.com" || host == "wrco-40036.sh.gfp.tencent-cloud.com"))
            throw std::runtime_error("图片地址不受支持");
        return url;
    };
    std::string url = checkedUrl(source);
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
    if (!curl) throw std::runtime_error("图片网络初始化失败");
    std::string bytes;
    // Keep the cookie file stable through libcurl's lazy load and redirects.
    std::unique_lock<std::recursive_mutex> sessionLock(sessionMutex, std::defer_lock);
    if (!cookiePath.empty()) {
        sessionLock.lock();
        recoverFile(cookiePath);
        curl_easy_setopt(curl.get(), CURLOPT_COOKIEFILE, cookiePath.c_str());
    }
    curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, UserAgent);
    curl_easy_setopt(curl.get(), CURLOPT_REFERER, "https://weread.qq.com/");
    curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, 12L);
    curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(curl.get(), CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl.get(), CURLOPT_XFERINFODATA, cancel);
    curl_easy_setopt(curl.get(), CURLOPT_XFERINFOFUNCTION, +[](void* data, curl_off_t, curl_off_t, curl_off_t, curl_off_t) -> int {
        return data && static_cast<const std::atomic<bool>*>(data)->load() ? 1 : 0;
    });
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &bytes);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, +[](char* data, size_t size, size_t count, void* output) -> size_t {
        auto& bytes = *static_cast<std::string*>(output);
        if (size && count > (16 * 1024 * 1024 - bytes.size()) / size) return 0;
        try { bytes.append(data, size * count); } catch (...) { return 0; }
        return size * count;
    });
    for (int redirects = 0; redirects <= 3; ++redirects) {
        if (cancel && cancel->load()) throw std::runtime_error("请求已取消");
        bytes.clear();
        curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
        const auto code = curl_easy_perform(curl.get());
        long status = 0;
        curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status);
        if (code != CURLE_OK) throw std::runtime_error(std::string("图片下载失败：") + curl_easy_strerror(code));
        if (status == 200) return bytes;
        char* target = nullptr;
        curl_easy_getinfo(curl.get(), CURLINFO_REDIRECT_URL, &target);
        if (status >= 300 && status < 400 && target && redirects < 3) url = checkedUrl(target);
        else throw std::runtime_error("图片下载失败 (HTTP " + std::to_string(status) + ")");
    }
    throw std::runtime_error("图片跳转次数过多");
}

}
