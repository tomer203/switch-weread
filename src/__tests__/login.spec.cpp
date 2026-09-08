#include "login.hpp"

#include <cassert>
#include <fstream>
#include <unistd.h>
#include <cstdio>
#include <memory>
#include <stdexcept>

int main() {
    assert(curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK);
    char path[] = "/tmp/weread-cookie-test-XXXXXX";
    const int fd = mkstemp(path); assert(fd >= 0); close(fd);
    {
        std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
        assert(curl);
        const auto write = [&](const char* value) {
            std::ofstream file(path);
            file << "# Netscape HTTP Cookie File\n.weread.qq.com\tTRUE\t/\tTRUE\t0\twr_vid\t" << value << '\n';
            assert(file.good());
        };
        for (const char* value : {"123", "123", "456"}) {
            write(value);
            weread::reloadSessionCookies(curl.get(), path);
            curl_slist* cookies = nullptr;
            assert(curl_easy_getinfo(curl.get(), CURLINFO_COOKIELIST, &cookies) == CURLE_OK);
            std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> owned(cookies, curl_slist_free_all);
            assert(cookies && !cookies->next);
            const std::string line(cookies->data);
            assert(line.substr(line.rfind('\t') + 1) == value);
        }
        { std::ofstream file(path); file << "# Netscape HTTP Cookie File\n"; }
        weread::reloadSessionCookies(curl.get(), path);
        curl_slist* cookies = nullptr;
        assert(curl_easy_getinfo(curl.get(), CURLINFO_COOKIELIST, &cookies) == CURLE_OK && !cookies);
    }
    assert(std::remove(path) == 0);
    curl_global_cleanup();
    assert(weread::needsSessionRenewal(200, R"({"errCode":-2012})"));
    assert(weread::needsSessionRenewal(401, ""));
    assert(weread::needsSessionRenewal(200, R"({"errCode":-2010})"));
    assert(!weread::needsSessionRenewal(200, R"({"succ":1})"));
    assert(!weread::needsSessionRenewal(503, "unavailable"));
    assert(!weread::needsSessionRenewal(200, "<html>reader</html>"));
    const auto parse = [](const char* text) {
        std::unique_ptr<json_t, decltype(&json_decref)> response(json_loads(text, JSON_ALLOW_NUL, nullptr), json_decref);
        assert(response);
        return weread::parseLogin(response.get());
    };
    using weread::LoginState;
    assert(parse("{}").state == LoginState::Pending);
    assert(parse(R"({"succeed":false,"logicCode":"NEED_OTP"})").state == LoginState::NeedOtp);
    assert(parse(R"({"succeed":false,"logicCode":"OTP_NOT_MATCH"})").state == LoginState::InvalidOtp);
    for (const char* response : {
            R"({"succeed":true,"webLoginVid":123456,"accessToken":"test-token"})",
            R"({"succeed":true,"webLoginVid":"123456","accessToken":"test-token"})"}) {
        const auto login = parse(response);
        assert(login.state == LoginState::Complete && login.vid == "123456" && login.token == "test-token");
    }
    for (const char* response : {
            R"({"succeed":false,"logicCode":"OTP_EXPIRED"})",
            R"({"succeed":false,"logicCode":"LOGIN_TIMEOUT"})",
            R"({"succeed":false,"logicCode":"UNKNOWN"})",
            R"({"needRemoteLoginVerify":true})",
            R"({"succeed":true,"vid":123456,"accessToken":"test-token"})",
            R"({"succeed":true,"webLoginVid":0,"accessToken":"test-token"})",
            R"({"succeed":true,"webLoginVid":"12\u000034","accessToken":"test-token"})",
            R"({"succeed":true,"webLoginVid":123456})",
            R"({"succeed":true,"webLoginVid":123456,"accessToken":"bad\r\nCookie: injected"})"}) {
        bool rejected = false;
        try { parse(response); } catch (const std::runtime_error&) { rejected = true; }
        assert(rejected);
    }
}
