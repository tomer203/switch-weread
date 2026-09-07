#include "protocol.hpp"

#include <algorithm>
#include <cassert>
#include <iostream>
#include <stdexcept>

int main() {
    using namespace weread;
    // Interoperability vectors checked against the independent web-protocol reference.
    assert(encodeId("3300008485") == "3f132fa0813ab69d0g015bb5");
    assert(encodeId("1") == "c4c329b011c4ca4238a0201");
    assert(sign({{"b", "3f132fa0813ab69d0g015bb5"}, {"c", "c4c329b011c4ca4238a0201"},
        {"ct", "1700000000"}, {"r", "169"}, {"st", "0"}}) == "ac1395b5");
    assert(percentEncode("书 &/?") == "%E4%B9%A6%20%26%2F%3F");
    assert(percentEncode("!'()*") == "!'()*"); // JavaScript encodeURIComponent contract.
    assert(decodeChapter("XJjYW") == "abc");
    assert(decodeChapter("XPHA+5Zgg5cDavJyM5LiW55WM44Cw77+L2jC8cD48W97nrKzkuozmrrXmraPmlofjgII8L3A+") ==
        "<p>你好，世界。🙂</p><p>第二段正文。</p>");
    const std::string body = "transport-fragment";
    auto checksum = md5(body);
    std::transform(checksum.begin(), checksum.end(), checksum.begin(), [](unsigned char c) {
        return c >= 'a' && c <= 'f' ? c - 'a' + 'A' : c;
    });
    assert(verifyPiece(checksum + body) == body);
    bool rejected = false;
    try { verifyPiece(checksum + "tampered"); } catch (const std::runtime_error&) { rejected = true; }
    assert(rejected);
    rejected = false;
    try { decodeChapter("X%%"); } catch (const std::runtime_error&) { rejected = true; }
    assert(rejected);
    rejected = false;
    try { encodeId("../../private"); } catch (const std::runtime_error&) { rejected = true; }
    assert(rejected);
    std::cout << "protocol: request signing, content decoding and rejection checks passed\n";
}
