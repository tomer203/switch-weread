#pragma once

#include <jansson.h>
#include <curl/curl.h>
#include <string>

namespace weread {

enum class LoginState { Pending, NeedOtp, InvalidOtp, Complete };

struct ILoginResult {
    LoginState state;
    std::string vid, token;
};

void reloadSessionCookies(CURL* curl, const std::string& path);
ILoginResult parseLogin(json_t* response);
bool needsSessionRenewal(long status, const std::string& response);

}
