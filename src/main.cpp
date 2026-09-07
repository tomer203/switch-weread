#include <SDL.h>
#include <SDL_ttf.h>
#include <SDL_image.h>
#include <switch.h>

#include "client.hpp"
#include "reader.hpp"
#include "reading.hpp"
#include "shelf.hpp"
#include "settings.hpp"
#include "view.hpp"
#include "protocol.hpp"
#include "qrcodegen.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <functional>
#include <future>
#include <fstream>
#include <map>
#include <limits>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <vector>

namespace {

constexpr const char* DataPath = "sdmc:/switch/switch-weread";
constexpr int Width = 1280, Height = 720, ListSize = 7;
enum class Screen { Login, Shelf, Chapters, Reader, Settings, Logout };

void showFatal(const char* message) {
    consoleInit(nullptr);
    std::printf("Switch WeRead\n\n%s\n\nPress + to exit.\n", message);
    PadState pad;
    padInitializeDefault(&pad);
    while (appletMainLoop()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
        consoleUpdate(nullptr);
    }
    consoleExit(nullptr);
}

void run(SDL_Renderer* renderer, const PlFontData& fontData, bool powerReady) {
    using namespace weread;
    using Clock = std::chrono::steady_clock;
    const auto progressPath = std::string(DataPath) + "/progress.json";
    recoverFile(progressPath);
    Json progress(json_load_file(progressPath.c_str(), JSON_REJECT_DUPLICATES, nullptr), json_decref);
    if (!progress) {
        struct stat existing;
        if (stat(progressPath.c_str(), &existing) == 0)
            throw std::runtime_error("Cannot read progress.json. The original file has been preserved.");
        progress.reset(json_pack("{s:{},s:i,s:b}", "books", "fontSize", 30, "dark", 0));
    }
    if (!json_is_object(progress.get()) || !json_is_object(json_object_get(progress.get(), "books")))
        throw std::runtime_error("Invalid progress.json. The original file has been preserved.");
    auto settings = readSettings(progress.get());
    int& fontSize = settings.fontSize;
    bool& dark = settings.dark;
    auto openFont = [&](int size, bool serif = false) {
        TTF_Font* font = serif ? TTF_OpenFont("romfs:/SourceHanSerifCN-Regular.otf", size) :
            TTF_OpenFontRW(SDL_RWFromConstMem(fontData.address, fontData.size), 1, size);
        if (!font) throw std::runtime_error(TTF_GetError());
        TTF_SetFontHinting(font, TTF_HINTING_LIGHT);
        TTF_SetFontKerning(font, 1);
        return font;
    };
    std::unique_ptr<TTF_Font, decltype(&TTF_CloseFont)> bodyFont(openFont(fontSize), TTF_CloseFont);
    std::unique_ptr<TTF_Font, decltype(&TTF_CloseFont)> labelFont(openFont(22), TTF_CloseFont);
    std::unique_ptr<TTF_Font, decltype(&TTF_CloseFont)> titleFont(openFont(36), TTF_CloseFont);

    std::unique_ptr<TTF_Font, decltype(&TTF_CloseFont)> shelfFont(openFont(24), TTF_CloseFont);
    std::unique_ptr<TTF_Font, decltype(&TTF_CloseFont)> smallFont(openFont(18), TTF_CloseFont);
    std::map<std::pair<int,int>, std::unique_ptr<TTF_Font, decltype(&TTF_CloseFont)>> fonts;
    const FontLookup documentFont = [&](const ITextStyle& style) {
        const int size = static_cast<int>(fontSize * style.scale);
        const int flags = (style.bold ? TTF_STYLE_BOLD : 0) | (style.italic ? TTF_STYLE_ITALIC : 0);
        const auto key = std::make_pair(size, flags);
        auto it = fonts.find(key);
        if (it == fonts.end()) {
            auto font = std::unique_ptr<TTF_Font, decltype(&TTF_CloseFont)>(openFont(size, settings.serif), TTF_CloseFont);
            TTF_SetFontStyle(font.get(), flags);
            it = fonts.emplace(key, std::move(font)).first;
        }
        return it->second.get();
    };
    Client api(std::string(DataPath) + "/session.cookies");
    std::future<std::function<void()>> pending;
    ReadingTime readingTime;
    std::future<void> reporting;
    std::shared_ptr<Client> reportClient;
    auto lastReport = Clock::now();
    AppletHookCookie hook;
    appletHook(&hook, +[](AppletHookType type, void* state) {
        if (type == AppletHookType_OnFocusState || type == AppletHookType_OnResume)
            static_cast<ReadingTime*>(state)->pause();
    }, &readingTime);
    auto unhook = std::unique_ptr<AppletHookCookie, decltype(&appletUnhook)>(&hook, appletUnhook);
    const auto sendTime = [&] {
        if (reporting.valid()) return;
        auto intervals = readingTime.take();
        if (intervals.empty()) return;
        reportClient = std::make_shared<Client>(std::string(DataPath) + "/session.cookies");
        reporting = std::async(std::launch::async, [client = reportClient, intervals = std::move(intervals)] {
            for (const auto& [book, seconds] : intervals) {
                try { client->reportTime(book, seconds); }
                catch (const std::exception&) { break; }
            }
        });
        lastReport = Clock::now();
    };
    Screen screen = Screen::Login, settingsReturn = Screen::Login;
    size_t settingSelection = 0;
    auto lastStatusUpdate = Clock::now() - std::chrono::minutes(1);
    std::string clockText;
    u32 battery = 0;
    bool batteryAvailable = false;
    std::string message, loading, uid, otp;
    IDocument document;
    std::vector<IBook> books;
    std::vector<IChapter> chapters;
    std::vector<IPage> pages;
    std::string search;
    ShelfOrder order = ShelfOrder::Recent;
    std::vector<size_t> visibleBooks;
    size_t shelfSelection = 0;
    std::map<std::string, int64_t> localRead;
    std::map<std::string, Texture> covers;
    std::future<std::map<std::string, std::string>> coverLoad;
    std::vector<std::string> requestedCovers;
    auto coverStop = std::make_shared<std::atomic<bool>>(false);
    auto* savedBooks = json_object_get(progress.get(), "books");
    const char* savedId; json_t* savedBook;
    json_object_foreach(savedBooks, savedId, savedBook) localRead[savedId] = json_integer_value(json_object_get(savedBook, "readAt"));
    const auto filterShelf = [&] {
        const auto selectedId = shelfSelection < visibleBooks.size() ? books[visibleBooks[shelfSelection]].id : "";
        visibleBooks = shelfItems(books, search, order, localRead);
        const auto found = std::find_if(visibleBooks.begin(), visibleBooks.end(), [&](size_t i) { return books[i].id == selectedId; });
        shelfSelection = found == visibleBooks.end() ? 0 : static_cast<size_t>(found - visibleBooks.begin());
    };
    size_t bookIndex = 0, chapterIndex = 0, chapterSelection = 0, page = 0;
    bool loginActive = false, needsOtp = false;
    auto loginDeadline = Clock::now(), nextPoll = Clock::now();
    std::vector<uint8_t> qr(qrcodegen_BUFFER_LEN_FOR_VERSION(10));
    std::vector<uint8_t> qrTemp(qr.size());

    auto persist = [&] {
        writeSettings(progress.get(), settings);
        if (!pages.empty() && bookIndex < books.size() && chapterIndex < chapters.size()) {
            localRead[books[bookIndex].id] = std::time(nullptr);
            json_object_set_new(progress.get(), "lastBook", json_string(books[bookIndex].id.c_str()));
            json_object_set_new(json_object_get(progress.get(), "books"), books[bookIndex].id.c_str(),
                json_pack("{s:i,s:I,s:I}", "chapter", chapters[chapterIndex].uid, "offset", static_cast<json_int_t>(pages.at(page).offset), "readAt", static_cast<json_int_t>(localRead[books[bookIndex].id])));
        }
        std::unique_ptr<char, decltype(&std::free)> serialized(json_dumps(progress.get(), JSON_COMPACT), std::free);
        if (!serialized) throw std::runtime_error("无法编码阅读位置");
        saveFile(progressPath, serialized.get());
    };
    auto reflow = [&](const IDocument& content, size_t offset) {
        auto layout = layoutDocument(renderer, content, fontSize, documentFont);
        if (layout.empty()) throw std::runtime_error("本章没有可显示的内容");
        if (&content != &document) document = content;
        pages = std::move(layout);
        page = documentPage(pages, offset);
    };
    auto start = [&](const std::string& label, std::function<std::function<void()>()> work) {
        if (pending.valid()) return;
        loading = label;
        message.clear();
        pending = std::async(std::launch::async, std::move(work));
    };
    auto loadShelf = [&] {
        start("正在读取书架…", [&]() -> std::function<void()> {
            auto result = api.shelf();
            return [&, result = std::move(result)] {
                const auto selectedId = shelfSelection < visibleBooks.size() ? books[visibleBooks[shelfSelection]].id : "";
                visibleBooks.clear(); books = result;
                bookIndex = 0; filterShelf();
                const auto selected = std::find_if(visibleBooks.begin(), visibleBooks.end(), [&](size_t i) { return books[i].id == selectedId; });
                if (selected != visibleBooks.end()) shelfSelection = selected - visibleBooks.begin();
                covers.clear(); requestedCovers.clear();
                chapters.clear();
                pages.clear();
                screen = Screen::Shelf;
            };
        });
    };
    auto beginLogin = [&] {
        loginActive = false;
        uid.clear();
        otp.clear();
        needsOtp = false;
        screen = Screen::Login;
        start("正在获取登录二维码…", [&]() -> std::function<void()> {
            auto result = api.beginLogin();
            return [&, result] {
                const auto url = "https://weread.qq.com/web/confirm?uid=" + result;
                if (!qrcodegen_encodeText(url.c_str(), qrTemp.data(), qr.data(), qrcodegen_Ecc_MEDIUM,
                        1, 10, qrcodegen_Mask_AUTO, true))
                    throw std::runtime_error("无法生成登录二维码");
                uid = result;
                loginActive = true;
                loginDeadline = Clock::now() + std::chrono::minutes(2);
                nextPoll = Clock::now();
            };
        });
    };
    auto openChapter = [&](size_t index, size_t offset) {
        const auto bookId = books.at(bookIndex).id;
        const auto chapterInfo = chapters.at(index);
        *coverStop = true; requestedCovers.clear();
        start("正在读取章节…", [&, bookId, chapterInfo, index, offset]() -> std::function<void()> {
            auto result = api.chapter(bookId, chapterInfo);
            return [&, result = std::move(result), index, offset] {
                reflow(result, offset);
                chapterIndex = chapterSelection = index;
                screen = Screen::Reader;
                message = document.warning;
                persist();
            };
        });
    };
    auto openBook = [&] {
        const auto bookId = books.at(bookIndex).id;
        start("正在读取目录…", [&, bookId]() -> std::function<void()> {
            auto result = api.chapters(bookId);
            return [&, result = std::move(result), bookId] {
                chapters = result;
                pages.clear();
                chapterIndex = chapterSelection = 0;
                screen = Screen::Chapters;
                if (chapters.empty()) return;
                const auto* saved = json_object_get(json_object_get(progress.get(), "books"), bookId.c_str());
                const auto savedUid = json_integer_value(json_object_get(saved, "chapter"));
                const auto offset = json_integer_value(json_object_get(saved, "offset"));
                const auto previous = std::find_if(chapters.begin(), chapters.end(), [&](const IChapter& item) { return item.uid == savedUid; });
                if (previous != chapters.end()) openChapter(previous - chapters.begin(), static_cast<size_t>(std::max<json_int_t>(0, offset)));
            };
        });
    };

    struct stat cookies;
    if (stat((std::string(DataPath) + "/session.cookies").c_str(), &cookies) == 0 && cookies.st_size > 64) {
        loadShelf();
    } else {
        beginLogin();
    }

    auto fill = [&](SDL_Rect rect, SDL_Color color) {
        SDL_SetRenderDrawColor(renderer, color.r, color.g, color.b, 255);
        SDL_RenderFillRect(renderer, &rect);
    };
    auto draw = [&](const std::string& value, int x, int y, TTF_Font* font, SDL_Color color, int maxWidth = 1088) {
        if (value.empty()) return;
        std::unique_ptr<SDL_Surface, decltype(&SDL_FreeSurface)> surface(
            TTF_RenderUTF8_Blended(font, value.c_str(), color), SDL_FreeSurface);
        if (!surface) throw std::runtime_error(TTF_GetError());
        std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)> texture(
            SDL_CreateTextureFromSurface(renderer, surface.get()), SDL_DestroyTexture);
        if (!texture) throw std::runtime_error(SDL_GetError());
        const SDL_Rect source{0, 0, std::min(maxWidth, surface->w), surface->h};
        const SDL_Rect target{x, y, source.w, source.h};
        SDL_RenderCopy(renderer, texture.get(), &source, &target);
    };

    PadState pad;
    padInitializeDefault(&pad);
    hidInitializeTouchScreen();
    bool touched = false;
    bool running = true;
    bool dirty = true;
    while (running && appletMainLoop()) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_QUIT) running = false;
            if (event.type == SDL_WINDOWEVENT) dirty = true;
        }
        if (coverLoad.valid() && coverLoad.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try {
                for (const auto& [url, bytes] : coverLoad.get()) covers[url] = imageTexture(renderer, bytes);
            } catch (const std::exception&) { /* Missing covers retain the book title and author. */ }
            dirty = true;
        }
        if (screen == Screen::Shelf && !coverLoad.valid()) {
            std::vector<std::string> urls;
            const auto first = shelfSelection / 8 * 8;
            for (size_t i = first; i < std::min(first + 8, visibleBooks.size()); ++i) {
                const auto& url = books[visibleBooks[i]].cover;
                if (!url.empty()) urls.push_back(url);
            }
            if (urls != requestedCovers) {
                requestedCovers = urls;
                covers.clear();
                coverStop = std::make_shared<std::atomic<bool>>(false);
                coverLoad = std::async(std::launch::async, [urls, stop = coverStop] {
                    std::map<std::string, std::string> result;
                    for (const auto& url : urls) {
                        if (stop->load()) break;
                        try {
                            const auto path = std::string(DataPath) + "/covers/" + md5(url);
                            std::ifstream input(path, std::ios::binary);
                            std::string bytes;
                            if (input) {
                                input.seekg(0, std::ios::end);
                                const auto size = input.tellg();
                                if (size > 0 && size <= 8 * 1024 * 1024) { input.seekg(0); bytes.assign(std::istreambuf_iterator<char>(input), {}); }
                            }
                            if (bytes.empty() || bytes.size() > 8 * 1024 * 1024) {
                                bytes = Client::asset(url, stop.get()); saveFile(path, bytes);
                            }
                            result.emplace(url, std::move(bytes));
                        } catch (const std::exception&) { /* A failed cover cannot hide a book. */ }
                    }
                    return result;
                });
            }
        }
        if (reporting.valid() && reporting.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try { reporting.get(); } catch (const std::exception&) { /* Failed intervals are not replayed. */ }
        }
        if (pending.valid() && pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try {
                auto complete = pending.get();
                loading.clear();
                complete();
            } catch (const std::exception& error) {
                message = error.what();
                loading.clear();
                loginActive = false;
            }
            dirty = true;
        }
        if (screen == Screen::Login && loginActive && !pending.valid()) {
            if (otp.empty() && Clock::now() >= loginDeadline) {
                loginActive = false;
                message = "二维码已过期，按 X 重新获取";
                dirty = true;
            } else if (Clock::now() >= nextPoll) {
                const auto loginUid = uid;
                const auto loginOtp = otp;
                start(otp.empty() ? "等待微信扫码确认…" : "正在验证…", [&, loginUid, loginOtp]() -> std::function<void()> {
                    const auto state = api.pollLogin(loginUid, loginOtp);
                    return [&, state] {
                        if (state == LoginState::Complete) {
                            otp.clear();
                            needsOtp = false;
                            loginActive = false;
                            uid.clear();
                            loadShelf();
                        } else if (state == LoginState::NeedOtp || state == LoginState::InvalidOtp) {
                            loginActive = false;
                            needsOtp = true;
                            otp.clear();
                            message = state == LoginState::InvalidOtp ? "验证码错误，按 A 重新输入" : "需要双重认证，按 A 输入手机收到的验证码";
                        } else {
                            nextPoll = Clock::now() + std::chrono::seconds(2);
                        }
                    };
                });
                dirty = true;
            }
        }

        padUpdate(&pad);
        u64 buttons = padGetButtonsDown(&pad);
        HidTouchScreenState touch = {};
        hidGetTouchScreenStates(&touch, 1);
        if (touch.count && !touched && !pending.valid()) {
            const auto& point = touch.touches[0];
            if (point.x >= 1090 && point.y < 88 && screen != Screen::Logout) {
                buttons |= HidNpadButton_StickL;
            } else if (screen == Screen::Settings && point.y >= 154 && point.y < 616) {
                settingSelection = std::min<size_t>((point.y - 154) / 66, 6);
                buttons |= HidNpadButton_A;
            } else if (screen == Screen::Login && needsOtp) {
                buttons |= HidNpadButton_A;
            } else if (screen == Screen::Reader) {
                buttons |= point.x < Width / 3 ? HidNpadButton_Left :
                    point.x > Width * 2 / 3 ? HidNpadButton_Right : HidNpadButton_B;
            } else if (screen == Screen::Shelf && point.x >= 64 && point.x < 1216 && point.y >= 168 && point.y < 608) {
                const auto col = (point.x - 64) / 288, row = (point.y - 168) / 224;
                const size_t target = shelfSelection / 8 * 8 + row * 4 + col;
                if (target < visibleBooks.size()) { shelfSelection = target; buttons |= HidNpadButton_A; }
            } else if (screen == Screen::Chapters && point.y >= 154 && point.y < 616) {
                size_t& selection = chapterSelection;
                const size_t count = chapters.size();
                const size_t target = selection / ListSize * ListSize + (point.y - 154) / 66;
                if (target < count) { selection = target; buttons |= HidNpadButton_A; }
            }
        }
        touched = touch.count > 0;
        if (buttons & HidNpadButton_Plus) running = false;
        if (buttons && !pending.valid()) {
            dirty = true;
            try {
                if (buttons & HidNpadButton_Y) { dark = !dark; persist(); }
                if ((buttons & HidNpadButton_StickL) && screen != Screen::Logout) {
                    if (screen == Screen::Settings) screen = settingsReturn;
                    else { persist(); message.clear(); settingsReturn = screen; screen = Screen::Settings; settingSelection = 0; }
                    buttons = 0;
                }
                if (screen == Screen::Settings) {
                    if ((buttons & HidNpadButton_AnyUp) && settingSelection) --settingSelection;
                    if ((buttons & HidNpadButton_AnyDown) && settingSelection < 6) ++settingSelection;
                    if (buttons & HidNpadButton_B) { persist(); screen = settingsReturn; }
                    if (buttons & (HidNpadButton_A | HidNpadButton_AnyLeft | HidNpadButton_AnyRight)) {
                        const size_t offset = pages.empty() ? 0 : pages.at(page).offset;
                        if (settingSelection == 0) settings.serif = !settings.serif;
                        if (settingSelection == 1) fontSize = std::clamp(fontSize + ((buttons & HidNpadButton_AnyLeft) ? -2 : 2), 24, 40);
                        if (settingSelection == 2) settings.showProgress = !settings.showProgress;
                        if (settingSelection == 3) settings.showClock = !settings.showClock;
                        if (settingSelection == 4) settings.showBattery = !settings.showBattery;
                        if (settingSelection == 5) settings.showHelp = !settings.showHelp;
                        if (settingSelection == 6) dark = !dark;
                        if (settingSelection <= 1) {
                            fonts.clear();
                            bodyFont.reset(openFont(fontSize));
                            if (!pages.empty()) reflow(document, offset);
                        }
                        persist();
                    }
                } else if (screen == Screen::Login) {
                    if (buttons & HidNpadButton_X) beginLogin();
                    else if (buttons & HidNpadButton_A) {
                        if (!needsOtp) beginLogin();
                        else {
                            SwkbdConfig keyboard;
                            if (R_FAILED(swkbdCreate(&keyboard, 0))) throw std::runtime_error("无法打开验证码键盘");
                            swkbdConfigMakePresetDefault(&keyboard);
                            swkbdConfigSetType(&keyboard, SwkbdType_NumPad);
                            swkbdConfigSetHeaderText(&keyboard, "微信读书双重认证");
                            swkbdConfigSetGuideText(&keyboard, "请输入手机收到的四位验证码");
                            swkbdConfigSetStringLenMin(&keyboard, 4);
                            swkbdConfigSetStringLenMax(&keyboard, 4);
                            char input[16] = {};
                            const auto result = swkbdShow(&keyboard, input, sizeof(input));
                            swkbdClose(&keyboard);
                            if (R_SUCCEEDED(result) && *input) {
                                otp = input;
                                needsOtp = false;
                                loginActive = true;
                                nextPoll = Clock::now();
                            }
                        }
                    }
                } else if (screen == Screen::Logout) {
                    if (buttons & HidNpadButton_B) screen = Screen::Shelf;
                    if (buttons & HidNpadButton_A) {
                        if (reportClient) reportClient->cancel();
                        if (reporting.valid()) {
                            try { reporting.get(); } catch (const std::exception&) {}
                        }
                        readingTime = ReadingTime{};
                        start("正在退出登录…", [&]() -> std::function<void()> {
                            api.logout();
                            return [&] {
                                visibleBooks.clear();
                                shelfSelection = 0;
                                books.clear(); pages.clear(); chapters.clear(); beginLogin();
                            };
                        });
                    }
                } else if (screen == Screen::Shelf) {
                    const auto before = shelfSelection;
                    shelfSelection = moveShelf(shelfSelection, visibleBooks.size(),
                        (buttons & HidNpadButton_AnyRight) ? 1 : (buttons & HidNpadButton_AnyLeft) ? -1 : 0,
                        (buttons & HidNpadButton_AnyDown) ? 1 : (buttons & HidNpadButton_AnyUp) ? -1 : 0,
                        (buttons & HidNpadButton_R) ? 1 : (buttons & HidNpadButton_L) ? -1 : 0);
                    if (before != shelfSelection) { message.clear(); if (before / 8 != shelfSelection / 8) { *coverStop = true; requestedCovers.clear(); } }
                    if ((buttons & HidNpadButton_A) && shelfSelection < visibleBooks.size()) { bookIndex = visibleBooks[shelfSelection]; openBook(); }
                    if (buttons & HidNpadButton_X) {
                        SwkbdConfig keyboard;
                        if (R_FAILED(swkbdCreate(&keyboard, 0))) throw std::runtime_error("无法打开搜索键盘");
                        swkbdConfigMakePresetDefault(&keyboard); swkbdConfigSetHeaderText(&keyboard, "搜索书名或作者");
                        swkbdConfigSetType(&keyboard, SwkbdType_All);
                        swkbdConfigSetInitialText(&keyboard, search.c_str()); swkbdConfigSetStringLenMax(&keyboard, 64);
                        char input[257] = {}; const auto result = swkbdShow(&keyboard, input, sizeof(input)); swkbdClose(&keyboard);
                        if (R_SUCCEEDED(result)) { search = input; filterShelf(); }
                    }
                    if (buttons & HidNpadButton_B) { search.clear(); filterShelf(); }
                    if (buttons & HidNpadButton_ZL) { order = static_cast<ShelfOrder>((static_cast<int>(order) + 1) % 3); filterShelf(); }
                    if (buttons & HidNpadButton_StickR) loadShelf();
                    if (buttons & HidNpadButton_Minus) screen = Screen::Logout;
                    if (buttons & HidNpadButton_ZR) {
                        const char* last = json_string_value(json_object_get(progress.get(), "lastBook"));
                        if (last) {
                            const auto found = std::find_if(books.begin(), books.end(), [&](const IBook& b) { return b.id == last; });
                            if (found != books.end()) { bookIndex = found - books.begin(); openBook(); }
                        }
                    }
                } else if (screen == Screen::Chapters) {
                    size_t& selection = chapterSelection;
                    const size_t count = chapters.size();
                    if (count) {
                        if ((buttons & HidNpadButton_AnyUp) && selection) --selection;
                        if ((buttons & HidNpadButton_AnyDown) && selection + 1 < count) ++selection;
                        if (buttons & HidNpadButton_L) selection = selection > ListSize ? selection - ListSize : 0;
                        if (buttons & HidNpadButton_R) selection = std::min(selection + ListSize, count - 1);
                        if (buttons & HidNpadButton_A) {
                            openChapter(chapterSelection, 0);
                        }
                    }
                    if (buttons & HidNpadButton_B) {
                        if (!pages.empty()) screen = Screen::Reader;
                        else screen = Screen::Shelf;
                    }
                    if ((buttons & HidNpadButton_Minus) && screen == Screen::Chapters) {
                        pages.clear();
                        screen = Screen::Shelf;
                    }
                } else if (screen == Screen::Reader) {
                    const size_t pageCount = pages.size();
                    if (buttons & (HidNpadButton_AnyRight | HidNpadButton_R | HidNpadButton_A)) {
                        if (page + 1 < pageCount) { ++page; persist(); }
                        else if (chapterIndex + 1 < chapters.size()) openChapter(chapterIndex + 1, 0);
                        else message = "已到本书末尾";
                    }
                    if (buttons & (HidNpadButton_AnyLeft | HidNpadButton_L)) {
                        if (page) { --page; persist(); }
                        else if (chapterIndex) openChapter(chapterIndex - 1, std::numeric_limits<size_t>::max());
                    }
                    if (buttons & (HidNpadButton_ZL | HidNpadButton_ZR)) {
                        const size_t offset = pages.empty() ? 0 : pages.at(page).offset;
                        fontSize = std::clamp(fontSize + ((buttons & HidNpadButton_ZR) ? 2 : -2), 24, 40);
                        fonts.clear();
                        bodyFont.reset(openFont(fontSize));
                        reflow(document, offset);
                        persist();
                    }
                    if (buttons & HidNpadButton_B) screen = Screen::Chapters;
                    if (buttons & HidNpadButton_Minus) { pages.clear(); screen = Screen::Shelf; filterShelf(); }
                }
            } catch (const std::exception& error) { message = error.what(); }
        }

        const bool reading = running && screen == Screen::Reader && !pending.valid() &&
            !pages.empty() && appletGetFocusState() == AppletFocusState_InFocus;
        readingTime.tick(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count(),
            reading ? books.at(bookIndex).id : "", reading, buttons != 0 || touch.count > 0);
        if (!reporting.valid() && (Clock::now() - lastReport >= std::chrono::seconds(30) || !reading)) {
            try { sendTime(); } catch (const std::exception&) { /* Reading continues if time sync is unavailable. */ }
        }

        if (Clock::now() - lastStatusUpdate >= std::chrono::seconds(30)) {
            const auto now = std::time(nullptr);
            char time[6] = {};
            if (const auto* local = std::localtime(&now)) std::strftime(time, sizeof(time), "%H:%M", local);
            clockText = time;
            batteryAvailable = powerReady && R_SUCCEEDED(psmGetBatteryChargePercentage(&battery));
            lastStatusUpdate = Clock::now(); dirty = true;
        }
        if (dirty) {
            const SDL_Color background = dark ? SDL_Color{23, 26, 29, 255} : SDL_Color{246, 243, 235, 255};
            const SDL_Color foreground = dark ? SDL_Color{231, 228, 218, 255} : SDL_Color{36, 47, 49, 255};
            const SDL_Color muted = dark ? SDL_Color{169, 177, 179, 255} : SDL_Color{88, 105, 107, 255};
            const SDL_Color selected = dark ? SDL_Color{45, 64, 65, 255} : SDL_Color{222, 232, 225, 255};
            fill({0, 0, Width, Height}, background);
            const std::string title = screen == Screen::Settings ? "设置" : screen == Screen::Reader && !chapters.empty() ? chapters[chapterIndex].title :
                screen == Screen::Chapters && !books.empty() ? books[bookIndex].title : "微信读书";
            draw(title, screen == Screen::Shelf ? 64 : 96, 40, titleFont.get(), foreground, 880);
            if (screen != Screen::Logout) draw(screen == Screen::Settings ? "返回" : "设置", 1120, 48, labelFont.get(), foreground, 96);
            if (screen == Screen::Reader) {
                std::string status;
                if (settings.showClock) status = clockText;
                if (settings.showBattery && batteryAvailable) status += (status.empty() ? "" : "    ") + std::string("电量 ") + std::to_string(battery) + "%";
                draw(status, 96, 94, smallFont.get(), muted, 700);
            }

            std::string help;
            if (screen == Screen::Login) {
                draw(needsOtp ? "双重认证：请输入手机验证码" : "用微信扫一扫，在手机上确认登录", 570, 240, bodyFont.get(), foreground, 600);
                draw(needsOtp ? "按 A 打开数字键盘，输入四位验证码" : "登录后读取你的微信读书书架", 570, 308, labelFont.get(), muted, 600);
                draw("X 刷新二维码     + 退出", 570, 380, labelFont.get(), muted, 600);
                if (!uid.empty() && loginActive) {
                    const int size = qrcodegen_getSize(qr.data()), scale = 320 / (size + 8);
                    fill({132, 194, (size + 8) * scale, (size + 8) * scale}, {255, 255, 255, 255});
                    for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x)
                        if (qrcodegen_getModule(qr.data(), x, y))
                            fill({132 + (x + 4) * scale, 194 + (y + 4) * scale, scale, scale}, {0, 0, 0, 255});
                }
                help = "扫码仅用于登录微信读书";
            } else if (screen == Screen::Settings) {
                draw("阅读显示与字体，修改后自动保存", 96, 94, labelFont.get(), muted);
                const std::vector<std::pair<std::string, std::string>> rows{
                    {"正文字体", settings.serif ? "思源宋体" : "系统字体"}, {"字号", std::to_string(fontSize)},
                    {"显示阅读进度", settings.showProgress ? "开" : "关"}, {"显示当前时间", settings.showClock ? "开" : "关"},
                    {"显示剩余电量", settings.showBattery ? "开" : "关"}, {"显示阅读按键提示", settings.showHelp ? "开" : "关"},
                    {"阅读主题", dark ? "夜间" : "日间"}};
                for (size_t i = 0; i < rows.size(); ++i) {
                    const int y = 154 + static_cast<int>(i) * 66;
                    if (i == settingSelection) fill({80, y, 1120, 58}, selected);
                    draw(rows[i].first, 100, y + 10, labelFont.get(), foreground, 660);
                    draw(rows[i].second, 870, y + 10, labelFont.get(), foreground, 300);
                }
                help = "上下 选择    A/左右 修改    B 返回    按下左摇杆 返回";
            } else if (screen == Screen::Logout) {
                draw("退出当前微信读书账号？", 96, 238, bodyFont.get(), foreground);
                draw("这会清除本机登录凭据，阅读位置仍会保留。", 96, 310, labelFont.get(), muted);
                help = "A 退出登录    B 取消    + 退出应用";
            } else if (screen == Screen::Reader) {
                drawPage(renderer, pages.at(page), documentFont, foreground);
                if (settings.showProgress) draw(std::to_string(page + 1) + " / " + std::to_string(pages.size()),
                    1040, 94, labelFont.get(), muted, 160);
                help = settings.showHelp ? "L/R 翻页  B 目录  - 书架  ZL/ZR 字号  Y 日夜  按左摇杆 设置  + 退出" : "";
            } else if (screen == Screen::Shelf) {
                const auto sortName = order == ShelfOrder::Recent ? "最近阅读" : order == ShelfOrder::Title ? "书名" : "书架顺序";
                draw(std::string(sortName) + " · " + std::to_string(visibleBooks.size()) + " 本" + (search.empty() ? "" : " · 搜索：" + search), 64, 104, labelFont.get(), muted, 624);
                const char* last = json_string_value(json_object_get(progress.get(), "lastBook"));
                if (last) {
                    const auto found = std::find_if(books.begin(), books.end(), [&](const IBook& b) { return b.id == last; });
                    if (found != books.end()) draw("ZR 继续：" + found->title, 720, 104, labelFont.get(), foreground, 496);
                }
                const auto first = shelfSelection / 8 * 8;
                for (size_t i = first; i < std::min(first + 8, visibleBooks.size()); ++i) {
                    const auto& book = books[visibleBooks[i]]; const auto cover = covers.find(book.cover);
                    drawBook(renderer, book, cover == covers.end() ? Texture{} : cover->second,
                        {64 + static_cast<int>((i-first)%4)*288,168 + static_cast<int>((i-first)/4)*224,272,212},
                        i == shelfSelection, dark, shelfFont.get(), smallFont.get());
                }
                if (visibleBooks.empty()) draw(search.empty() ? "书架为空，请先在微信读书加入电子书。" : "没有匹配的书，按 B 清除搜索。", 96, 300, bodyFont.get(), muted);
                draw(std::to_string(visibleBooks.empty() ? 0 : shelfSelection/8+1) + " / " + std::to_string((visibleBooks.size()+7)/8), 990, 48, smallFont.get(), muted, 100);
                help = "方向键 选书   A 打开   L/R 翻页   X 搜索   B 清除   ZL 排序   ZR 继续   右摇杆 刷新   左摇杆 设置   - 账号   + 退出";
            } else {
                const size_t selection = chapterSelection;
                const size_t count = chapters.size();
                const size_t first = selection / ListSize * ListSize;
                for (size_t i = first; i < std::min(first + ListSize, count); ++i) {
                    const int y = 154 + static_cast<int>(i - first) * 66;
                    if (i == selection) fill({80, y - 2, 1120, 62}, selected);
                    draw(chapters[i].title, 100, y + 3, bodyFont.get(), foreground, 1070);
                }
                if (!count) draw("这本书暂无可读取的目录。", 96, 240, bodyFont.get(), muted);
                draw(std::to_string(count ? selection + 1 : 0) + " / " + std::to_string(count), 1060, 94, labelFont.get(), muted, 120);
                help = "↑↓ 选择    A 读本章    L/R 翻列表    B 返回    - 书架    + 退出";
            }
            if (screen == Screen::Shelf && message.empty() && shelfSelection < visibleBooks.size()) {
                const auto& selectedBook = books[visibleBooks[shelfSelection]];
                draw(selectedBook.title + "  ·  " + selectedBook.author, 64, 621, labelFont.get(), foreground, 1152);
            }
            draw(loading.empty() ? message : loading, 96, 621, labelFont.get(), message.empty() ? muted : SDL_Color{186, 85, 63, 255});
            draw(help, screen == Screen::Shelf ? 64 : 96, 671, screen == Screen::Shelf ? smallFont.get() : labelFont.get(), muted, 1152);
            SDL_RenderPresent(renderer);
            dirty = false;
        }
        svcSleepThread(16000000);
    }
    *coverStop = true;
    if (coverLoad.valid()) { try { coverLoad.get(); } catch (const std::exception&) {} }
    readingTime.pause();
    if (reporting.valid()) {
        if (reporting.wait_for(std::chrono::seconds(3)) != std::future_status::ready) reportClient->cancel();
        try { reporting.get(); } catch (const std::exception&) {}
    }
    try {
        sendTime();
        if (reporting.valid()) {
            if (reporting.wait_for(std::chrono::seconds(3)) != std::future_status::ready) reportClient->cancel();
            reporting.get();
        }
    } catch (const std::exception&) { /* Closing the app does not replay unconfirmed intervals. */ }
    api.cancel();
    if (pending.valid()) {
        try { pending.get(); } catch (const std::exception&) { /* Request cancellation during exit. */ }
    }
    persist();
}

}

int main(int, char**) {
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    if (R_FAILED(socketInitializeDefault())) { showFatal("Network service initialization failed."); return 1; }
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) { socketExit(); showFatal("HTTP initialization failed."); return 1; }
    if (R_FAILED(plInitialize(PlServiceType_User))) { curl_global_cleanup(); socketExit(); showFatal("System font service unavailable."); return 1; }
    const bool powerReady = R_SUCCEEDED(psmInitialize());
    if (R_FAILED(romfsInit())) { if (powerReady) psmExit(); plExit(); curl_global_cleanup(); socketExit(); showFatal("Application font resources unavailable."); return 1; }
    int result = 0;
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    try {
        for (const char* path : {"sdmc:/switch", DataPath, "sdmc:/switch/switch-weread/covers"})
            if (mkdir(path, 0700) != 0 && errno != EEXIST) throw std::runtime_error("Cannot create the data directory on the SD card.");
        if (SDL_Init(SDL_INIT_VIDEO) != 0 || TTF_Init() != 0) throw std::runtime_error("SDL initialization failed.");
        window = SDL_CreateWindow("Switch WeRead", 0, 0, Width, Height, SDL_WINDOW_SHOWN);
        if (!window) throw std::runtime_error(SDL_GetError());
        renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
        if (!renderer) throw std::runtime_error(SDL_GetError());
        SDL_RenderSetLogicalSize(renderer, Width, Height);
        IMG_Init(IMG_INIT_JPG | IMG_INIT_PNG | IMG_INIT_WEBP);
        PlFontData font;
        if (R_FAILED(plGetSharedFontByType(&font, PlSharedFontType_ChineseSimplified)))
            throw std::runtime_error("Chinese system font unavailable.");
        std::srand(static_cast<unsigned>(std::time(nullptr)));
        run(renderer, font, powerReady);
    } catch (const std::exception& error) {
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        renderer = nullptr;
        window = nullptr;
        SDL_Quit();
        showFatal(error.what());
        result = 1;
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    IMG_Quit();
    TTF_Quit();
    SDL_Quit();
    romfsExit();
    if (powerReady) psmExit();
    plExit();
    curl_global_cleanup();
    socketExit();
    return result;
}
