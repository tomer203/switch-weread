#include "client.hpp"

#include <SDL_image.h>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unistd.h>

int main() {
    char directory[] = "/tmp/switch-weread-network-XXXXXX";
    assert(mkdtemp(directory));
    const auto path = std::string(directory) + "/cookies";
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) return 1;
    int result = 0;
    try {
        const auto cover = weread::Client::asset("https://wfqqreader-1252317822.image.myqcloud.com/cover/744/31733744/t6_31733744.jpg");
        auto* image = IMG_Load_RW(SDL_RWFromConstMem(cover.data(), cover.size()), 1);
        assert(image && image->w > 0 && image->h > 0);
        SDL_FreeSurface(image);
        bool untrustedRejected = false;
        try { weread::Client::asset("https://wfqqreader-1252317822.image.myqcloud.com.example.org/cover.jpg"); }
        catch (const std::runtime_error& error) { untrustedRejected = std::string(error.what()) == "图片地址不受支持"; }
        assert(untrustedRejected);
        std::cout << "live: Tencent Cloud book cover decoded; lookalike host rejected\n";
        if (const char* cookies = std::getenv("WEREAD_TEST_COOKIES")) {
            weread::Client first(cookies), second(cookies);
            const auto shelf = first.shelf();
            const auto marks = first.highlights("31733744");
            std::cout << "live: cloud highlights endpoint parsed (" << marks.size() << " entries)\n";
            assert(!shelf.empty());
            assert(second.shelf().size() == shelf.size());
            assert(first.shelf().size() == shelf.size());
            weread::Client reopened(cookies);
            assert(reopened.shelf().size() == shelf.size());
            std::cout << "live: shared and reopened clients reuse persisted session successfully\n";
            const auto archive = weread::Client::asset("https://res.weread.qq.com/wrco/tar_31733744_4", nullptr, cookies);
            const auto images = weread::unpackImages(archive);
            assert(!images.empty());
            for (const auto& [name, bytes] : images) {
                (void)name;
                auto* image = IMG_Load_RW(SDL_RWFromConstMem(bytes.data(), bytes.size()), 1);
                assert(image && image->w > 0 && image->h > 0);
                SDL_FreeSurface(image);
            }
            std::cout << "live: authenticated preface resource redirect and image decoding passed\n";
        }
        weread::Client client(path);
        const auto uid = client.beginLogin();
        assert(!uid.empty());
        std::cout << "live: official QR login identifier received (not logged in)\n";
        bool rejected = false;
        try { client.shelf(); } catch (const std::runtime_error& error) {
            rejected = std::string(error.what()).find("-2010") != std::string::npos;
        }
        assert(rejected);
        std::cout << "live: unauthenticated shelf correctly rejected\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        result = 1;
    }
    curl_global_cleanup();
    std::remove(path.c_str());
    rmdir(directory);
    return result;
}
