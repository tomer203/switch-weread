#pragma once

#include "login.hpp"
#include "highlights.hpp"
#include "document.hpp"
#include "sync.hpp"

#include <curl/curl.h>
#include <jansson.h>

#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace weread {

struct IBook {
    std::string id, title, author, cover;
    int64_t readTime = 0;
    int progress = -1;
};

struct IChapter {
    int uid;
    std::string title, resources;
    int64_t wordCount = 1;
};

using Json = std::unique_ptr<json_t, decltype(&json_decref)>;

class Client : public IReadingRemote {
public:
    explicit Client(std::string cookiePath);
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    std::string beginLogin();
    LoginState pollLogin(const std::string& uid, const std::string& otp = "");
    void logout();
    void cancel();
    std::vector<IBook> shelf();
    std::vector<IHighlight> highlights(const std::string& bookId);
    std::vector<IChapter> chapters(const std::string& bookId);
    IDocument chapter(const std::string& bookId, const IChapter& chapter);
    static std::string asset(const std::string& url, const std::atomic<bool>* cancel = nullptr, const std::string& cookiePath = "");
    std::string accountId();
    std::string readingProgress(const std::string& bookId) override;
    std::string prepareReport(const std::string& bookId, const std::string& cloud, int seconds, int64_t timestamp, bool refresh) override;
    void sendReport(const std::string& bookId, const std::string& payload) override;

private:
    CURL* _curl;
    std::string _cookiePath;
    std::atomic<bool> _cancelled = false;
    std::map<std::string, std::string> _readingSessions;
    std::string _readingToken;
    std::map<std::string, std::string> _bookFormats;

    std::string request(const std::string& path, const std::string& body, bool post, bool longPoll = false, long timeout = 30, bool allowRenewal = true);
    Json jsonRequest(const std::string& path, const std::string& body = "", bool post = false, bool longPoll = false);
    std::string piece(const std::string& bookId, int chapterUid, const char* suffix, int st, const std::string& ps);
    std::string cookies() const;
    void saveCookies();
};

}
