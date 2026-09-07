#pragma once

#include <map>
#include <string>

namespace weread {

std::string md5(const std::string& input);
std::string encodeId(const std::string& id);
std::string percentEncode(const std::string& value);
std::string sign(const std::map<std::string, std::string>& fields);
std::string verifyPiece(const std::string& response);
std::string decodeChapter(const std::string& encoded);

}
