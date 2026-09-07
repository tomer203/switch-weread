#include "login.hpp"

#include <cassert>
#include <memory>
#include <stdexcept>

int main() {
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
