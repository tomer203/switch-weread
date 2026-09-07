#pragma once

#include <jansson.h>
#include <string>

namespace weread {

enum class LoginState { Pending, NeedOtp, InvalidOtp, Complete };

struct ILoginResult {
    LoginState state;
    std::string vid, token;
};

ILoginResult parseLogin(json_t* response);

}
