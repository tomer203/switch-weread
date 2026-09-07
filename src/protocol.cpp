#include <mbedtls/base64.h>
#include <mbedtls/md5.h>

#include "protocol.hpp"

#include <algorithm>
#include <cstdint>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace weread {

static std::string hex(uint64_t value) {
    std::ostringstream stream;
    stream << std::hex << value;
    return stream.str();
}

std::string md5(const std::string& input) {
    unsigned char digest[16];
    if (mbedtls_md5_ret(reinterpret_cast<const unsigned char*>(input.data()), input.size(), digest))
        throw std::runtime_error("无法计算请求摘要");
    std::ostringstream stream;
    for (unsigned char byte : digest)
        stream << std::hex << std::setw(2) << std::setfill('0') << static_cast<unsigned>(byte);
    return stream.str();
}

std::string encodeId(const std::string& id) {
    if (id.empty() || id.size() > 32 || id.find_first_not_of("0123456789") != std::string::npos)
        throw std::runtime_error("书籍或章节标识无效");
    const auto digest = md5(id);
    std::string output = digest.substr(0, 3) + "32" + digest.substr(30);
    for (size_t offset = 0; offset < id.size(); offset += 9) {
        if (offset) output += 'g';
        const auto part = hex(std::stoul(id.substr(offset, 9)));
        const auto size = hex(part.size());
        output += (size.size() < 2 ? "0" : "") + size + part;
    }
    if (output.size() < 20) output += digest.substr(0, 20 - output.size());
    return output + md5(output).substr(0, 3);
}

std::string percentEncode(const std::string& value) {
    const char* digits = "0123456789ABCDEF";
    std::string output;
    for (unsigned char c : value) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~' ||
            c == '!' || c == '\'' || c == '(' || c == ')' || c == '*') {
            output += c;
        } else {
            output += '%';
            output += digits[c >> 4];
            output += digits[c & 15];
        }
    }
    return output;
}

std::string sign(const std::map<std::string, std::string>& fields) {
    std::string query;
    for (const auto& [key, value] : fields) {
        if (!query.empty()) query += '&';
        query += key + '=' + percentEncode(value);
    }
    uint32_t a = 0x15051505, b = a;
    for (size_t i = query.size(); i > 1; i -= 2) {
        a = (a ^ (static_cast<uint32_t>(static_cast<unsigned char>(query[i - 1])) << ((query.size() - i + 1) % 30))) & 0x7fffffff;
        b = (b ^ (static_cast<uint32_t>(static_cast<unsigned char>(query[i - 2])) << ((i - 1) % 30))) & 0x7fffffff;
    }
    return hex(a + b);
}

std::string verifyPiece(const std::string& response) {
    if (response.size() <= 32) throw std::runtime_error("章节响应不完整");
    const auto body = response.substr(32);
    auto digest = md5(body);
    std::transform(digest.begin(), digest.end(), digest.begin(), [](unsigned char c) {
        return c >= 'a' && c <= 'f' ? c - 'a' + 'A' : c;
    });
    if (response.substr(0, 32) != digest) throw std::runtime_error("章节校验失败，请重新加载");
    return body;
}

// Implements the web reader's transport encoding; the server still enforces book access.
// Protocol reference and license: vendor/weread-reference-LICENSE.
std::string decodeChapter(const std::string& encoded) {
    if (encoded.size() < 2 || encoded.size() > 8 * 1024 * 1024)
        throw std::runtime_error("章节内容长度无效");
    std::string text = encoded.substr(1);
    std::vector<size_t> swaps;
    if (text.size() >= 4 && text.size() < 11) {
        swaps = {0, 2};
    } else if (text.size() >= 11) {
        const size_t tail = std::min<size_t>(4, (text.size() + 9) / 10);
        const size_t modulus = text.size() - tail - 2;
        const size_t digits = std::to_string(modulus).size();
        std::string seed;
        for (size_t i = 0; i < tail; ++i) {
            unsigned char c = text[text.size() - 1 - i];
            uint32_t value = 0;
            for (unsigned bit = 0; bit < 8; ++bit) value |= ((c >> bit) & 1u) << (bit * 2);
            seed += std::to_string(value);
        }
        for (size_t i = 0; swaps.size() < 10 && i + digits < seed.size(); i += digits) {
            swaps.push_back(std::stoul(seed.substr(i, digits)) % modulus);
            swaps.push_back(std::stoul(seed.substr(i + 1, digits)) % modulus);
        }
    }
    for (size_t i = swaps.size(); i >= 2; i -= 2) {
        std::swap(text[swaps[i - 1] + 1], text[swaps[i - 2] + 1]);
        std::swap(text[swaps[i - 1]], text[swaps[i - 2]]);
    }
    std::vector<unsigned char> decoded(text.size());
    size_t length = 0;
    if (mbedtls_base64_decode(decoded.data(), decoded.size(), &length,
            reinterpret_cast<const unsigned char*>(text.data()), text.size()) != 0)
        throw std::runtime_error("章节编码不受支持");
    return std::string(reinterpret_cast<const char*>(decoded.data()), length);
}

}
