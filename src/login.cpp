#include "login.hpp"

#include <stdexcept>

namespace weread {

void reloadSessionCookies(CURL* curl, const std::string& path) {
    // libcurl 7.69 on Switch consumes the file list after loading it.
    // Reset and register the file on every request, including after renewal.
    if (curl_easy_setopt(curl, CURLOPT_COOKIELIST, "ALL") != CURLE_OK ||
        curl_easy_setopt(curl, CURLOPT_COOKIEFILE, nullptr) != CURLE_OK ||
        curl_easy_setopt(curl, CURLOPT_COOKIEFILE, path.c_str()) != CURLE_OK ||
        curl_easy_setopt(curl, CURLOPT_COOKIELIST, "RELOAD") != CURLE_OK)
        throw std::runtime_error("无法加载登录凭据");
}

bool needsSessionRenewal(long status, const std::string& response) {
    if (status == 401) return true;
    if (status != 200) return false;
    auto* body = json_loadb(response.data(), response.size(), JSON_REJECT_DUPLICATES, nullptr);
    const auto code = json_integer_value(json_object_get(body, "errCode"));
    json_decref(body);
    return code == -2012 || code == -2010;
}

ILoginResult parseLogin(json_t* response) {
    if (!json_is_object(response)) throw std::runtime_error("登录响应格式无效");
    if (json_is_true(json_object_get(response, "succeed"))) {
        auto* value = json_object_get(response, "webLoginVid");
        const char* text = json_string_value(value);
        const auto vid = text ? std::string(text, json_string_length(value)) :
            json_is_integer(value) ? std::to_string(json_integer_value(value)) : "";
        if (vid.empty() || vid.size() > 20 || vid.find_first_not_of("0123456789") != std::string::npos ||
                vid.find_first_not_of('0') == std::string::npos)
            throw std::runtime_error("登录成功响应中的用户标识无效");
        auto* tokenValue = json_object_get(response, "accessToken");
        const char* tokenText = json_string_value(tokenValue);
        const std::string token = tokenText ? std::string(tokenText, json_string_length(tokenValue)) : "";
        if (token.empty() || token.size() > 4096) throw std::runtime_error("登录凭据无效");
        for (const unsigned char c : token)
            if (c <= 32 || c >= 127 || c == ';' || c == ',' || c == '"' || c == '\\')
                throw std::runtime_error("登录凭据格式无效");
        return {LoginState::Complete, vid, token};
    }
    const char* codeText = json_string_value(json_object_get(response, "logicCode"));
    const std::string code = codeText ? codeText : "";
    if (code == "NEED_OTP") return {LoginState::NeedOtp, {}, {}};
    if (code == "OTP_NOT_MATCH") return {LoginState::InvalidOtp, {}, {}};
    if (code == "OTP_EXPIRED") throw std::runtime_error("验证码已过期，按 X 重新扫码");
    if (code == "LOGIN_TIMEOUT") throw std::runtime_error("二维码已过期，按 X 重新扫码");
    if (json_object_size(response) == 0) return {LoginState::Pending, {}, {}};
    throw std::runtime_error("登录未完成，请按 X 重新扫码");
}

}
