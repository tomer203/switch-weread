#include <SDL.h>
#include <SDL_ttf.h>
#include <SDL_image.h>
#include <switch.h>

#include "client.hpp"
#include "reader.hpp"
#include "reading.hpp"
#include "sync.hpp"
#include "downloads.hpp"
#include "pagination.hpp"
#include "voice.hpp"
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
#include <thread>
#include <sys/stat.h>
#include <vector>
#include <tuple>

namespace {

constexpr const char* DataPath = "sdmc:/switch/switch-weread";
constexpr int Width = 1280, Height = 720, ListSize = 7;
constexpr const char* PendingPageNumbers = "完整下载并计算全书页数后显示，当前显示百分比";
enum class Screen { Login, Shelf, Chapters, Reader, Downloads, DeleteDownload, Settings, Highlights, Logout };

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
    auto fontMutex = std::make_shared<std::mutex>();
    const auto closeFont = [fontMutex](TTF_Font* font) {
        std::lock_guard<std::mutex> lock(*fontMutex); TTF_CloseFont(font);
    };
    // Each worker owns its faces; serialize creation/destruction of the shared FreeType library.
    // https://freetype.org/freetype2/docs/reference/ft2-face_creation.html#ft_face
    const auto openFont = [fontMutex, fontData](int size, int face = 0, bool heading = false) {
        std::lock_guard<std::mutex> lock(*fontMutex);
        const char* path = face == 3 ? "romfs:/LXGWWenKaiLite-Regular.ttf" : heading ? "romfs:/SourceHanSansCN-Medium.otf" : face == 1 ?
            "romfs:/SourceHanSerifCN-Regular.otf" : "romfs:/SourceHanSansCN-Regular.otf";
        TTF_Font* font = face == 2 && !heading ? TTF_OpenFontRW(SDL_RWFromConstMem(fontData.address, fontData.size), 1, size) : TTF_OpenFont(path, size);
        if (!font) throw std::runtime_error(TTF_GetError());
        TTF_SetFontHinting(font, TTF_HINTING_LIGHT);
        TTF_SetFontKerning(font, 1);
        return font;
    };
    using OwnedFont = std::unique_ptr<TTF_Font, decltype(closeFont)>;
    OwnedFont bodyFont(openFont(fontSize), closeFont), labelFont(openFont(22), closeFont),
        titleFont(openFont(32, 0, true), closeFont), shelfFont(openFont(24), closeFont), smallFont(openFont(18), closeFont);
    const FontOpener fontOpener = [openFont, closeFont](int size, int face, bool heading) {
        return std::shared_ptr<TTF_Font>(openFont(size, face, heading), closeFont);
    };
    ReaderFonts fonts(fontOpener);
    const FontLookup documentFont = [&](const ITextStyle& style) { return fonts.get(fontSize, settings.font, style); };
    Client api(std::string(DataPath) + "/session.cookies");
    std::shared_ptr<ReadingLedger> ledger;
    std::shared_ptr<DownloadStore> offline;
    std::string account;
    const auto bindAccount = [&] {
        const auto id = api.accountId();
        if (id.empty()) { ledger.reset(); offline.reset(); account.clear(); return; }
        if (id == account) return;
        const char* previous = json_string_value(json_object_get(progress.get(), "account"));
        if (previous && id != previous) { json_object_set_new(progress.get(), "books", json_object()); json_object_del(progress.get(), "lastBook"); }
        json_object_set_new(progress.get(), "account", json_string(id.c_str()));
        account = id;
        ledger = std::make_shared<ReadingLedger>(std::string(DataPath) + "/reading-" + md5(id) + ".json");
        offline = std::make_shared<DownloadStore>(std::string(DataPath) + "/offline-" + md5(id));
    };
    bindAccount();
    std::future<std::function<void()>> pending;
    ReadingTime readingTime;
    AutoPageTimer autoPage;
    SpeechPlayer speech;
    ListeningTimer listeningTimer;
    IVoiceConfig voiceConfig;
    bool narrating = false, narrationPaused = false;
    std::string narratedPage;
    std::vector<size_t> speechOffsets;
    std::pair<size_t, size_t> speaking;
    int64_t lastFrame = 0;
    std::future<ISyncResult> reporting;
    std::shared_ptr<Client> reportClient;
    auto nextReport = Clock::now(), lastCheckpoint = Clock::now();
    int reportFailures = 0;
    std::string syncError;
    bool wasReading = false;
    const auto wallNow = [] { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); };
    AppletHookCookie hook;
    appletHook(&hook, +[](AppletHookType type, void* state) {
        if (type == AppletHookType_OnFocusState || type == AppletHookType_OnResume)
            static_cast<ReadingTime*>(state)->pause();
    }, &readingTime);
    auto unhook = std::unique_ptr<AppletHookCookie, decltype(&appletUnhook)>(&hook, appletUnhook);
    const auto sendTime = [&](const std::string& currentBook = "") {
        if (!ledger || reporting.valid()) return;
        readingTime.checkpoint(*ledger);
        nextReport = Clock::now() + std::chrono::seconds(30);
        if (!ledger->pending()) return;
        if (!reportClient) reportClient = std::make_shared<Client>(std::string(DataPath) + "/session.cookies");
        reporting = std::async(std::launch::async, [client = reportClient, saved = ledger, wallNow, currentBook] {
            return syncReading(*saved, *client, wallNow, currentBook);
        });
    };
    Screen screen = Screen::Login, settingsReturn = Screen::Login;
    size_t settingSelection = 0;
    auto lastStatusUpdate = Clock::now() - std::chrono::minutes(1);
    std::string clockText;
    u32 battery = 0;
    bool batteryAvailable = false;
    std::string message, loading, uid, otp;
    IDocument document;
    std::vector<IHighlight> highlights, renderedHighlights;
    std::string highlightStatus, highlightTarget;
    size_t highlightSelection = 0, selectionAnchor = 0, selectionCursor = 0;
    int highlightColor = 0;
    bool selecting = false;
    std::vector<std::pair<size_t, std::string>> selectionCharacters;
    DocumentCache chapterCache;
    std::vector<IDownload> downloads;
    size_t downloadSelection = 0;
    std::future<std::vector<std::string>> downloading;
    std::shared_ptr<Client> downloadClient;
    std::shared_ptr<std::atomic<bool>> downloadStop;
    auto downloadRevision = std::make_shared<std::atomic<unsigned>>(0);
    unsigned displayedDownloadRevision = 0;
    std::string downloadId;
    const auto stopDownload = [&] {
        if (downloadStop) *downloadStop = true;
        if (downloadClient) downloadClient->cancel();
        if (downloading.valid()) { try { downloading.get(); } catch (const std::exception&) {} }
    };
    std::shared_future<IDocument> prefetch;
    std::shared_ptr<Client> prefetchClient;
    std::string prefetchKey;
    std::vector<IBook> books;
    std::vector<IChapter> chapters;
    std::vector<IPage> pages;
    std::vector<size_t> bookPageCounts;
    std::future<std::vector<size_t>> pagination;
    auto paginationCancel = std::make_shared<std::atomic<bool>>(false);
    std::string paginationContext, paginationTask;
    unsigned paginationRevision = 0;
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
            auto* saved = json_object_get(json_object_get(progress.get(), "books"), books[bookIndex].id.c_str());
            if (!json_is_object(saved)) {
                saved = json_object();
                json_object_set_new(json_object_get(progress.get(), "books"), books[bookIndex].id.c_str(), saved);
            }
            json_object_set_new(saved, "chapter", json_integer(chapters[chapterIndex].uid));
            json_object_set_new(saved, "offset", json_integer(static_cast<json_int_t>(pages.at(page).offset)));
            json_object_set_new(saved, "readAt", json_integer(localRead[books[bookIndex].id]));
            writeHighlights(saved, highlights);
        }
        std::unique_ptr<char, decltype(&std::free)> serialized(json_dumps(progress.get(), JSON_COMPACT), std::free);
        if (!serialized) throw std::runtime_error("无法编码阅读位置");
        saveFile(progressPath, serialized.get());
    };
    const auto positionLabel = [&] {
        if (!settings.showProgress || pages.empty() || chapterIndex >= chapters.size()) return std::string{};
        return progressLabel(bookPercent(chapters, chapterIndex, document, pages.at(page).offset),
            settings.showPageNumbers, bookPageCounts, chapterIndex, page);
    };
    const auto changeProgressDisplay = [&] {
        settings.showProgress = true;
        settings.showPageNumbers = !settings.showPageNumbers;
        persist();
        if (settings.showPageNumbers && bookPageCounts.empty()) message = PendingPageNumbers;
        else message.clear();
    };
    auto reflow = [&](const IDocument& content, size_t offset) {
        auto layout = layoutDocument(renderer, content, fontSize, documentFont, readerGeometry(settings.sideMargin));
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
    const auto resetListeningTimer = [&] {
        const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
        const auto chapter = books.empty() || chapters.empty() ? "" : books[bookIndex].id + ":" + std::to_string(chapters[chapterIndex].uid);
        listeningTimer.start(now, settings.sleepMinutes, chapter);
    };
    const auto toggleNarration = [&] {
        if (pages.empty() || (screen != Screen::Reader && settingsReturn != Screen::Reader)) throw std::runtime_error("请先打开书籍章节再开始听书");
        if (!narrating) { voiceConfig = readVoiceConfig(std::string(DataPath) + "/credentials.json"); narrating = true; narrationPaused = false; narratedPage.clear(); resetListeningTimer(); }
        else narrationPaused = !narrationPaused;
        screen = Screen::Reader;
    };
    auto loadShelf = [&](bool refresh = false) {
        if (offline && !refresh) {
            auto cached = offline->shelf();
            if (!cached.empty()) { books = std::move(cached); filterShelf(); pages.clear(); chapters.clear(); screen = Screen::Shelf; return; }
        }
        start("正在读取书架…", [&]() -> std::function<void()> {
            auto result = api.shelf();
            std::string warning;
            try { if (offline) offline->saveShelf(result); }
            catch (const std::exception& error) { warning = error.what(); }
            return [&, result = std::move(result), warning] {
                const auto selectedId = shelfSelection < visibleBooks.size() ? books[visibleBooks[shelfSelection]].id : "";
                visibleBooks.clear(); books = result;
                bookIndex = 0; filterShelf();
                const auto selected = std::find_if(visibleBooks.begin(), visibleBooks.end(), [&](size_t i) { return books[i].id == selectedId; });
                if (selected != visibleBooks.end()) shelfSelection = selected - visibleBooks.begin();
                covers.clear(); requestedCovers.clear();
                chapters.clear();
                pages.clear();
                screen = Screen::Shelf;
                message = warning;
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
        const auto key = bookId + ":" + std::to_string(chapterInfo.uid);
        const auto show = [&, index, offset](const IDocument& result) {
            reflow(result, offset);
            chapterIndex = chapterSelection = index;
            screen = Screen::Reader;
            selecting = false;
            renderedHighlights = locateHighlights(document, highlights, chapters[index].uid);
            if (!highlightTarget.empty()) {
                const auto mark = std::find_if(renderedHighlights.begin(), renderedHighlights.end(), [&](const IHighlight& item) { return item.id == highlightTarget; });
                if (mark != renderedHighlights.end()) page = documentPage(pages, mark->start);
                highlightTarget.clear();
            }
            message = document.warning;
            if (chapterIndex >= bookPageCounts.size() || bookPageCounts[chapterIndex] != pages.size()) bookPageCounts.clear();
            if (bookPageCounts.empty()) ++paginationRevision;
            persist();
        };
        *coverStop = true; requestedCovers.clear();
        if (const auto cached = chapterCache.get(key)) {
            show(*cached);
            return;
        }
        const auto queued = prefetchKey == key ? prefetch : std::shared_future<IDocument>{};
        if (!queued.valid() && prefetchClient) prefetchClient->cancel();
        start("正在读取章节…", [&, bookId, chapterInfo, key, show, queued]() -> std::function<void()> {
            std::shared_ptr<IDocument> result;
            if (queued.valid()) {
                try { result = std::make_shared<IDocument>(queued.get()); }
                catch (const std::exception&) { /* Foreground load retries failed prefetches. */ }
            }
            if (!result && offline) result = offline->load(bookId, chapterInfo.uid);
            if (!result || !result->warning.empty()) {
                result = std::make_shared<IDocument>(api.chapter(bookId, chapterInfo));
                try { if (offline && result->warning.empty()) offline->save(bookId, chapterInfo.uid, *result); }
                catch (const std::exception& error) { result->warning = std::string("正文已加载，缓存失败：") + error.what(); }
            }
            return [&, result, key, show] {
                show(*result);
                chapterCache.put(key, result);
            };
        });
    };
    auto openBook = [&] {
        if (prefetchClient) prefetchClient->cancel();
        const auto bookId = books.at(bookIndex).id;
        start("正在读取目录…", [&, bookId]() -> std::function<void()> {
            auto result = offline ? offline->chapters(bookId) : std::vector<IChapter>{};
            const bool cached = !result.empty();
            std::string status;
            if (!cached) {
                result = api.chapters(bookId);
                try { if (offline) offline->begin(books.at(bookIndex), result); }
                catch (const std::exception& error) { status = error.what(); }
            }
            std::vector<IHighlight> marks;
            try { if (!cached) marks = api.highlights(bookId); }
            catch (const std::exception&) { status = "云端划线暂未同步，可按 X 重试"; }
            return [&, result = std::move(result), marks = std::move(marks), status, bookId] {
                highlights = parseHighlights(json_object_get(json_object_get(json_object_get(progress.get(), "books"), bookId.c_str()), "highlights"), true);
                highlights.insert(highlights.end(), marks.begin(), marks.end());
                highlightStatus = status; highlightSelection = 0; highlightTarget.clear();
                chapters = result; ++paginationRevision;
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

    const auto showDownloads = [&] {
        downloads = offline ? offline->list() : std::vector<IDownload>{};
        downloadSelection = downloads.empty() ? 0 : std::min(downloadSelection, downloads.size() - 1);
        screen = Screen::Downloads;
    };
    const auto startDownload = [&](const IBook& selected) {
        if (!offline) throw std::runtime_error("请先登录微信读书");
        if (downloading.valid()) throw std::runtime_error("请先暂停当前下载");
        if (prefetchClient) prefetchClient->cancel();
        downloadId = selected.id;
        downloadStop = std::make_shared<std::atomic<bool>>(false);
        downloadClient = std::make_shared<Client>(std::string(DataPath) + "/session.cookies");
        downloading = std::async(std::launch::async, [saved = offline, client = downloadClient, stop = downloadStop, revision = downloadRevision, selected]()
                -> std::vector<std::string> {
            const auto catalog = client->chapters(selected.id);
            std::vector<std::string> failures;
            if (stop->load()) return failures;
            saved->begin(selected, catalog); ++*revision;
            bool stored = false;
            for (const auto& chapter : catalog) {
                if (stop->load()) break;
                if (saved->cached(selected.id, chapter.uid)) continue;
                // A chapter that fails must not strand the rest of the book, but a transient
                // network or image error is worth a couple of quiet retries before giving up on it.
                for (int attempt = 0; attempt < 3 && !stop->load(); ++attempt) {
                    if (attempt) {
                        const int seconds = attempt == 1 ? 2 : 8;
                        for (int waited = 0; waited < seconds && !stop->load(); ++waited)
                            std::this_thread::sleep_for(std::chrono::seconds(1));
                    }
                    try {
                        const auto content = client->chapter(selected.id, chapter);
                        if (stop->load()) return failures;
                        saved->save(selected.id, chapter.uid, content);
                        stored = true;
                        break;
                    } catch (const std::exception& error) {
                        const std::string reason = error.what();
                        failures.push_back(chapter.title + "：" + reason);
                        // Size caps are structural; retrying only burns the backoff window.
                        if (reason.find("限制") != std::string::npos) break;
                    }
                }
            }
            // One recount for the whole download: bumping the revision per chapter restarts the
            // book-wide page count after every saved chapter, which is quadratic on large books.
            if (stored) ++*revision;
            return failures;
        });
        showDownloads();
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
            try {
                const auto result = reporting.get(); syncError = result.error;
                reportFailures = syncError.empty() ? 0 : std::min(4, reportFailures + 1);
                const int retry[] = {0, 5000, 30000, 120000, 480000};
                nextReport = Clock::now() + std::chrono::milliseconds(reportFailures ? retry[reportFailures] : result.retryMs);
            } catch (const std::exception& error) { syncError = error.what(); nextReport = Clock::now() + std::chrono::seconds(30); }
            dirty = true;
        }
        if (downloading.valid() && downloading.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try {
                const auto failures = downloading.get();
                if (downloadStop->load()) message = "下载已暂停";
                else if (failures.empty()) message = "全书已下载";
                // Report the first failure verbatim; it is the clue that tells us whether the cause
                // was the network, a missing style chunk, or a chapter that exceeds the size caps.
                else message = std::to_string(failures.size()) + " 章未完成，其余已保存：" + failures.front();
            }
            catch (const std::exception& error) { message = downloadStop->load() ? "下载已暂停" : error.what(); }
            downloads = offline->list(); ++paginationRevision; dirty = true;
        }
        if (displayedDownloadRevision != downloadRevision->load()) {
            displayedDownloadRevision = downloadRevision->load(); downloads = offline->list(); dirty = true;
        }
        if (pending.valid() && pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try {
                auto complete = pending.get();
                loading.clear();
                complete();
            } catch (const std::exception& error) {
                message = error.what();
                bookPageCounts.clear(); ++paginationRevision;
                narrating = false; speech.stop(); settings.autoPageSeconds = 0;
                loading.clear();
                loginActive = false;
            }
            dirty = true;
        }
        if (prefetch.valid() && prefetch.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try {
                if (!prefetchKey.empty()) chapterCache.put(prefetchKey, std::make_shared<IDocument>(prefetch.get()));
            } catch (const std::exception&) { /* A speculative load must not interrupt reading. */ }
            prefetch = {};
        }
        if (screen == Screen::Reader && !downloading.valid() && !pending.valid() && !prefetch.valid() && chapterIndex + 1 < chapters.size()) {
            const auto bookId = books.at(bookIndex).id;
            const auto next = chapters.at(chapterIndex + 1);
            const auto key = bookId + ":" + std::to_string(next.uid);
            if (key != prefetchKey && !chapterCache.get(key)) {
                prefetchKey = key;
                prefetchClient = std::make_shared<Client>(std::string(DataPath) + "/session.cookies");
                prefetch = std::async(std::launch::async, [client = prefetchClient, saved = offline, bookId, next] {
                    if (saved) if (auto cached = saved->load(bookId, next.uid)) return *cached;
                    auto content = client->chapter(bookId, next);
                    if (saved && content.warning.empty()) saved->save(bookId, next.uid, content);
                    return content;
                }).share();
            }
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
                            bindAccount(); reportClient.reset(); nextReport = Clock::now();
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
        bool manualSync = false;
        HidTouchScreenState touch = {};
        hidGetTouchScreenStates(&touch, 1);
        if (touch.count && !touched && !pending.valid()) {
            const auto& point = touch.touches[0];
            if (screen == Screen::Reader && point.y >= 88 && point.y < 138) {
                const auto seconds = (ledger ? ledger->pending() : 0) + readingTime.pendingSeconds();
                const auto status = readerStatusLayout(positionLabel(), seconds, labelFont.get(), smallFont.get());
                if (settings.showProgress && int(point.x) >= status.progress.x - 12) {
                    try { changeProgressDisplay(); } catch (const std::exception& error) { message = error.what(); }
                } else if (int(point.x) >= status.sync.x - 12 && int(point.x) < status.sync.x + status.sync.w + 12) manualSync = true;
                dirty = true;
            } else if (screen == Screen::Downloads && point.x >= 1090 && point.y < 88) {
                buttons |= HidNpadButton_B;
            } else if ((screen == Screen::Shelf || screen == Screen::Chapters) && point.x >= 900 && point.x < 1090 && point.y < 88) {
                buttons |= screen == Screen::Shelf ? HidNpadButton_Y : HidNpadButton_X;
            } else if (point.x >= 1090 && point.y < 88 && screen != Screen::Logout && screen != Screen::DeleteDownload) {
                buttons |= HidNpadButton_StickL;
            } else if (screen == Screen::Settings && point.y >= 154 && point.y < 616) {
                settingSelection = settingSelection / 8 * 8 + std::min<size_t>((point.y - 154) / 57, settingSelection / 8 ? 3 : 7);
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
            } else if (screen == Screen::Downloads && point.y >= 152 && point.y < 600) {
                const size_t target = downloadSelection / 4 * 4 + (point.y - 152) / 112;
                if (target < downloads.size()) { downloadSelection = target; dirty = true; }
            } else if (screen == Screen::Downloads && point.y >= 640) {
                buttons |= point.x < 380 ? HidNpadButton_A : point.x < 740 ? HidNpadButton_X : point.x < 1030 ? HidNpadButton_Y : HidNpadButton_B;
            } else if (screen == Screen::DeleteDownload && point.y >= 640) {
                buttons |= point.x < 640 ? HidNpadButton_A : HidNpadButton_B;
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
                if ((buttons & HidNpadButton_Y) && !selecting && screen == Screen::Reader) { dark = !dark; persist(); }
                if ((buttons & HidNpadButton_StickL) && screen != Screen::Logout && screen != Screen::DeleteDownload) {
                    if (screen == Screen::Settings) screen = settingsReturn;
                    else { selecting = false; persist(); message.clear(); settingsReturn = screen; screen = Screen::Settings; settingSelection = 0; }
                    buttons = 0;
                }
                if (screen == Screen::Settings) {
                    if ((buttons & HidNpadButton_AnyUp) && settingSelection) --settingSelection;
                    if ((buttons & HidNpadButton_AnyDown) && settingSelection < 12) ++settingSelection;
                    if (buttons & HidNpadButton_B) { persist(); screen = settingsReturn; }
                    if (buttons & (HidNpadButton_A | HidNpadButton_AnyLeft | HidNpadButton_AnyRight)) {
                        const size_t offset = pages.empty() ? 0 : pages.at(page).offset;
                        if (settingSelection == 0) settings.font = (settings.font + ((buttons & HidNpadButton_AnyLeft) ? 2 : 1)) % 3;
                        if (settingSelection == 1) fontSize = std::clamp(fontSize + ((buttons & HidNpadButton_AnyLeft) ? -2 : 2), 24, 40);
                        if (settingSelection == 2) settings.sideMargin = nextSideMargin(settings.sideMargin, buttons & HidNpadButton_AnyLeft);
                        if (settingSelection == 3) {
                            const int current = !settings.showProgress ? 2 : settings.showPageNumbers ? 1 : 0;
                            const int next = (current + ((buttons & HidNpadButton_AnyLeft) ? 2 : 1)) % 3;
                            settings.showProgress = next != 2; settings.showPageNumbers = next == 1;
                            if (next == 1 && bookPageCounts.empty()) message = PendingPageNumbers;
                            else if (message == PendingPageNumbers) message.clear();
                        }
                        if (settingSelection == 4) settings.showClock = !settings.showClock;
                        if (settingSelection == 5) settings.showBattery = !settings.showBattery;
                        if (settingSelection == 6) settings.showHelp = !settings.showHelp;
                        if (settingSelection == 7) dark = !dark;
                        if (settingSelection == 8) settings.background = (settings.background + ((buttons & HidNpadButton_AnyLeft) ? 3 : 1)) % 4;
                        if (settingSelection == 9) settings.autoPageSeconds = std::clamp(settings.autoPageSeconds + ((buttons & HidNpadButton_AnyLeft) ? -5 : 5), 0, 120);
                        if (settingSelection == 10) toggleNarration();
                        if (settingSelection == 11) {
                            settings.speechSpeed = std::clamp(settings.speechSpeed + ((buttons & HidNpadButton_AnyLeft) ? -25 : 25), 50, 200);
                            speech.setSpeed(settings.speechSpeed / 100.);
                        }
                        if (settingSelection == 12) {
                            const int values[]{0, 15, 30, 45, 60, 90, 120, -1};
                            const auto found = std::find(std::begin(values), std::end(values), settings.sleepMinutes);
                            const int index = found == std::end(values) ? 0 : int(found - std::begin(values));
                            settings.sleepMinutes = values[(index + ((buttons & HidNpadButton_AnyLeft) ? 7 : 1)) % 8];
                            resetListeningTimer();
                        }
                        if (settingSelection <= 2) {
                            if (settingSelection <= 1) fonts.clear();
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
                        if (ledger) readingTime.checkpoint(*ledger);
                        stopDownload();
                        if (reportClient) reportClient->cancel();
                        if (reporting.valid()) {
                            try { reporting.get(); } catch (const std::exception&) {}
                        }
                        readingTime = ReadingTime{};
                        reportClient.reset();
                        if (prefetchClient) prefetchClient->cancel();
                        prefetchKey.clear();
                        chapterCache.clear();
                        start("正在退出登录…", [&]() -> std::function<void()> {
                            api.logout();
                            return [&] {
                                ledger.reset(); offline.reset(); account.clear(); localRead.clear();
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
                    if (buttons & HidNpadButton_StickR) loadShelf(true);
                    if (buttons & HidNpadButton_Y) showDownloads();
                    if (buttons & HidNpadButton_Minus) screen = Screen::Logout;
                    if (buttons & HidNpadButton_ZR) {
                        const char* last = json_string_value(json_object_get(progress.get(), "lastBook"));
                        if (last) {
                            const auto found = std::find_if(books.begin(), books.end(), [&](const IBook& b) { return b.id == last; });
                            if (found != books.end()) { bookIndex = found - books.begin(); openBook(); }
                        }
                    }
                } else if (screen == Screen::Downloads) {
                    if ((buttons & HidNpadButton_AnyUp) && downloadSelection) --downloadSelection;
                    if ((buttons & HidNpadButton_AnyDown) && downloadSelection + 1 < downloads.size()) ++downloadSelection;
                    if (buttons & HidNpadButton_B) { screen = Screen::Shelf; filterShelf(); }
                    if (downloadSelection < downloads.size()) {
                        const auto selected = downloads[downloadSelection];
                        if (buttons & HidNpadButton_A) {
                            const auto found = std::find_if(books.begin(), books.end(), [&](const IBook& b) { return b.id == selected.book.id; });
                            if (found == books.end()) { books.push_back(selected.book); bookIndex = books.size() - 1; } else bookIndex = found - books.begin();
                            openBook();
                        }
                        if (buttons & HidNpadButton_X) {
                            if (downloading.valid() && downloadId == selected.book.id) { stopDownload(); showDownloads(); message = "下载已暂停"; }
                            else if (downloading.valid()) message = "请先暂停当前下载";
                            else startDownload(selected.book);
                        }
                        if (buttons & HidNpadButton_Y) { screen = Screen::DeleteDownload; message.clear(); }
                    }
                } else if (screen == Screen::DeleteDownload) {
                    if (buttons & HidNpadButton_B) screen = Screen::Downloads;
                    if ((buttons & HidNpadButton_A) && downloadSelection < downloads.size()) {
                        const auto id = downloads[downloadSelection].book.id;
                        if (downloading.valid() && downloadId == id) stopDownload();
                        if (prefetchClient) prefetchClient->cancel();
                        if (prefetch.valid()) { try { prefetch.get(); } catch (const std::exception&) {} prefetch = {}; }
                        offline->erase(id); chapterCache.clear(); prefetchKey.clear(); ++paginationRevision;
                        showDownloads(); message = "已清理下载，阅读位置和待同步时长已保留";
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
                    if (buttons & HidNpadButton_B) { screen = Screen::Shelf; filterShelf(); }
                    if ((buttons & HidNpadButton_Y) && !pages.empty()) screen = Screen::Reader;
                    if (buttons & HidNpadButton_X) startDownload(books.at(bookIndex));
                    if ((buttons & HidNpadButton_Minus) && screen == Screen::Chapters) {
                        pages.clear();
                        screen = Screen::Shelf;
                    }
                } else if (screen == Screen::Highlights) {
                    if ((buttons & HidNpadButton_AnyUp) && highlightSelection) --highlightSelection;
                    if ((buttons & HidNpadButton_AnyDown) && highlightSelection + 1 < highlights.size()) ++highlightSelection;
                    if (buttons & HidNpadButton_B) screen = Screen::Reader;
                    if ((buttons & HidNpadButton_Y) && highlightSelection < highlights.size() && highlights[highlightSelection].local) {
                        highlights.erase(highlights.begin() + highlightSelection);
                        if (highlightSelection && highlightSelection == highlights.size()) --highlightSelection;
                        renderedHighlights = locateHighlights(document, highlights, chapters[chapterIndex].uid);
                        persist();
                    }
                    if ((buttons & HidNpadButton_A) && highlightSelection < highlights.size()) {
                        const auto& mark = highlights[highlightSelection];
                        const auto chapter = std::find_if(chapters.begin(), chapters.end(), [&](const IChapter& item) { return item.uid == mark.chapter; });
                        if (chapter != chapters.end()) { highlightTarget = mark.id; openChapter(chapter - chapters.begin(), mark.local ? mark.start : 0); }
                    }
                    if (buttons & HidNpadButton_X) {
                        const auto bookId = books[bookIndex].id;
                        start("正在同步划线…", [&, bookId]() -> std::function<void()> {
                            auto marks = api.highlights(bookId);
                            return [&, marks = std::move(marks)] {
                                highlights.erase(std::remove_if(highlights.begin(), highlights.end(), [](const IHighlight& item) { return !item.local; }), highlights.end());
                                highlights.insert(highlights.end(), marks.begin(), marks.end());
                                highlightSelection = 0; highlightStatus.clear();
                                renderedHighlights = locateHighlights(document, highlights, chapters[chapterIndex].uid);
                            };
                        });
                    }
                } else if (screen == Screen::Reader && selecting) {
                    if (buttons & HidNpadButton_B) selecting = false;
                    if (buttons & (HidNpadButton_Left | HidNpadButton_L)) selectionCursor -= std::min(selectionCursor, size_t(buttons & HidNpadButton_L ? 10 : 1));
                    if (buttons & (HidNpadButton_Right | HidNpadButton_R)) selectionCursor = std::min(selectionCharacters.size() - 1, selectionCursor + size_t(buttons & HidNpadButton_R ? 10 : 1));
                    if (buttons & HidNpadButton_Y) selectionAnchor = selectionCursor;
                    if (buttons & (HidNpadButton_ZL | HidNpadButton_ZR)) highlightColor = (highlightColor + ((buttons & HidNpadButton_ZL) ? 2 : 1)) % 3;
                    if (buttons & HidNpadButton_A) {
                        const auto first = std::min(selectionAnchor, selectionCursor), last = std::max(selectionAnchor, selectionCursor);
                        IHighlight mark;
                        mark.chapter = chapters[chapterIndex].uid; mark.local = true; mark.color = highlightColor;
                        mark.start = selectionCharacters[first].first; mark.end = selectionCharacters[last].first + selectionCharacters[last].second.size();
                        mark.id = "local:" + std::to_string(mark.chapter) + ":" + std::to_string(mark.start) + ":" + std::to_string(mark.end);
                        for (size_t i = first; i <= last; ++i) mark.text += selectionCharacters[i].second;
                        highlights.erase(std::remove_if(highlights.begin(), highlights.end(), [&](const IHighlight& item) { return item.id == mark.id; }), highlights.end());
                        highlights.push_back(std::move(mark));
                        renderedHighlights = locateHighlights(document, highlights, chapters[chapterIndex].uid);
                        persist(); selecting = false;
                    }
                } else if (screen == Screen::Reader) {
                    if (buttons & HidNpadButton_AnyUp) toggleNarration();
                    if (buttons & HidNpadButton_AnyDown) { narrating = false; speech.stop(); narratedPage.clear(); }
                    if (buttons & HidNpadButton_X) {
                        selectionCharacters.clear();
                        for (const auto& item : pages[page].items) for (size_t i = 0; i < item.text.size();) {
                            const auto c = static_cast<unsigned char>(item.text[i]);
                            const size_t n = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
                            selectionCharacters.emplace_back(item.offset + i, item.text.substr(i, n)); i += n;
                        }
                        selectionAnchor = selectionCursor = 0;
                        selecting = !selectionCharacters.empty();
                    }
                    if (buttons & HidNpadButton_StickR) { screen = Screen::Highlights; highlightSelection = 0; }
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
                        if (narrating) {
                            settings.speechSpeed = std::clamp(settings.speechSpeed + ((buttons & HidNpadButton_ZR) ? 25 : -25), 50, 200);
                            speech.setSpeed(settings.speechSpeed / 100.); persist();
                        } else {
                        const size_t offset = pages.empty() ? 0 : pages.at(page).offset;
                        fontSize = std::clamp(fontSize + ((buttons & HidNpadButton_ZR) ? 2 : -2), 24, 40);
                        fonts.clear();
                        bodyFont.reset(openFont(fontSize));
                        reflow(document, offset);
                        persist();
                        }
                    }
                    if (buttons & HidNpadButton_B) screen = Screen::Chapters;
                    if (buttons & HidNpadButton_Minus) { pages.clear(); screen = Screen::Shelf; filterShelf(); }
                }
            } catch (const std::exception& error) { message = error.what(); }
        }

        const auto frameMs = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
        const bool focused = appletGetFocusState() == AppletFocusState_InFocus;
        if (narrating && (!focused || (lastFrame && frameMs - lastFrame > 2000))) narrationPaused = true;
        lastFrame = frameMs;
        const bool readerActive = running && screen == Screen::Reader && !pending.valid() && !pages.empty() && focused && !selecting;
        const auto pageKey = pages.empty() || books.empty() || chapters.empty() ? "" : books[bookIndex].id + ":" + std::to_string(chapters[chapterIndex].uid) + ":" + std::to_string(pages[page].offset) + ":" + std::to_string(fontSize);
        const auto chapterKey = books.empty() || chapters.empty() ? "" : books[bookIndex].id + ":" + std::to_string(chapters[chapterIndex].uid);
        const auto stopListening = [&] { narrating = false; speech.stop(); settings.autoPageSeconds = 0; message = "听书已按设定结束"; dirty = true; };
        if (narrating && listeningTimer.expired(frameMs, chapterKey)) stopListening();
        const auto advance = [&] {
            if (narrating && page + 1 >= pages.size() && listeningTimer.expired(frameMs, chapterKey, true)) { stopListening(); return; }
            if (page + 1 < pages.size()) { ++page; persist(); dirty = true; }
            else if (chapterIndex + 1 < chapters.size()) openChapter(chapterIndex + 1, 0);
            else { narrating = false; speech.stop(); settings.autoPageSeconds = 0; persist(); message = "已到本书末尾"; dirty = true; }
        };
        try {
            if (screen != Screen::Reader && screen != Screen::Settings) { narrating = false; speech.stop(); narratedPage.clear(); }
            speech.pause(!readerActive || !narrating || narrationPaused || narratedPage != pageKey);
            const bool wasSynthesizing = speech.busy();
            speech.update();
            if (wasSynthesizing != speech.busy()) dirty = true;
            if (narrating && readerActive && !narrationPaused) {
                if (narratedPage != pageKey) {
                    const auto content = speechPage(pages[page]);
                    if (content.text.empty()) advance();
                    else if (speech.start(voiceConfig, content.text, settings.speechSpeed / 100., pageKey)) {
                        speechOffsets = content.offsets; narratedPage = pageKey; dirty = true;
                    }
                } else if (speech.finished()) advance();
                else if (speech.canPrefetch() && page + 1 < pages.size()) {
                    const auto content = speechPage(pages[page + 1]);
                    if (!content.text.empty()) {
                        const auto nextKey = books[bookIndex].id + ":" + std::to_string(chapters[chapterIndex].uid) + ":" + std::to_string(pages[page + 1].offset) + ":" + std::to_string(fontSize);
                        speech.prefetch(voiceConfig, content.text, settings.speechSpeed / 100., nextKey);
                    }
                }
            }
            std::pair<size_t, size_t> current;
            if (narrating && narratedPage == pageKey) {
                const auto range = speech.range();
                if (range.first < range.second && range.second <= speechOffsets.size()) current = {speechOffsets[range.first], speechOffsets[range.second - 1] + 1};
            }
            if (current != speaking) { speaking = current; dirty = true; }

            if (autoPage.tick(frameMs, settings.autoPageSeconds, readerActive && !narrating, buttons != 0 || touch.count > 0, pageKey)) advance();
        } catch (const std::exception& error) { speech.stop(); narrating = false; message = error.what(); dirty = true; }
        const bool reading = readerActive && !narrating;
        readingTime.tick(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count(),
            reading ? books.at(bookIndex).id : "", reading, buttons != 0 || touch.count > 0);
        try {
            const bool leaving = wasReading && !reading;
            if (ledger && (leaving || Clock::now() - lastCheckpoint >= std::chrono::seconds(30))) {
                readingTime.checkpoint(*ledger); lastCheckpoint = Clock::now();
            }
            if (manualSync && !syncError.empty()) message = syncError;
            const auto seconds = (ledger ? ledger->pending() : 0) + readingTime.pendingSeconds();
            const bool due = Clock::now() >= nextReport && (!reading || seconds >= 60 || (ledger && ledger->awaitingConfirmation()));
            if (!reporting.valid() && (leaving || manualSync || due)) sendTime(reading ? books.at(bookIndex).id : "");
        } catch (const std::exception& error) { syncError = error.what(); nextReport = Clock::now() + std::chrono::seconds(30); }
        wasReading = reading;

        const auto currentPagination = pages.empty() || bookIndex >= books.size() ? std::string{} :
            books[bookIndex].id + ":" + std::to_string(fontSize) + ":" + std::to_string(settings.font) +
            ":" + std::to_string(settings.sideMargin) + ":" + std::to_string(paginationRevision);
        if (currentPagination != paginationContext) {
            *paginationCancel = true; bookPageCounts.clear(); paginationContext = currentPagination;
        }
        if (pagination.valid() && pagination.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try {
                auto counts = pagination.get();
                if (paginationTask == currentPagination && counts.size() == chapters.size() &&
                        chapterIndex < counts.size() && counts[chapterIndex] == pages.size()) bookPageCounts = std::move(counts);
                if (!bookPageCounts.empty() && message == PendingPageNumbers) message.clear();
            } catch (const std::exception&) { /* An unavailable chapter or a cancelled count keeps percentage mode. */ }
            dirty = true;
        }
        if (!currentPagination.empty() && !pagination.valid() && paginationTask != currentPagination && offline && !pending.valid()) {
            paginationTask = currentPagination;
            paginationCancel = std::make_shared<std::atomic<bool>>(false);
            pagination = std::async(std::launch::async, [saved = offline, id = books[bookIndex].id, catalog = chapters,
                    size = fontSize, face = settings.font, margin = settings.sideMargin, fontOpener, cancel = paginationCancel] {
                ReaderFonts counterFonts(fontOpener);
                const FontLookup lookup = [&](const ITextStyle& style) { return counterFonts.get(size, face, style); };
                const auto cancelled = [cancel] { return cancel->load(); };
                const auto geo = readerGeometry(margin);
                // The key records the text area so a layout change re-counts the book instead of reusing stale page totals.
                const auto key = "pages-v1:" + std::to_string(geo.width) + "x" + std::to_string(geo.height) +
                    ":" + std::to_string(size) + ":" + std::to_string(face);
                return paginateBook(*saved, id, catalog, key, [&](const IDocument& content) {
                    return countDocumentPages(content, size, lookup, cancelled, geo);
                }, cancelled);
            });
        }

        if (Clock::now() - lastStatusUpdate >= std::chrono::seconds(5)) {
            const auto now = std::time(nullptr);
            char time[6] = {};
            if (const auto* local = std::localtime(&now)) std::strftime(time, sizeof(time), "%H:%M", local);
            clockText = time;
            batteryAvailable = powerReady && R_SUCCEEDED(psmGetBatteryChargePercentage(&battery));
            lastStatusUpdate = Clock::now(); dirty = true;
        }
        if (dirty) {
            const SDL_Color papers[]{{246, 243, 235, 255}, {250, 250, 248, 255}, {222, 235, 222, 255}, {224, 230, 235, 255}};
            const SDL_Color background = dark ? SDL_Color{23, 26, 29, 255} : papers[settings.background];
            const SDL_Color foreground = dark ? SDL_Color{231, 228, 218, 255} : SDL_Color{36, 47, 49, 255};
            const SDL_Color muted = dark ? SDL_Color{169, 177, 179, 255} : SDL_Color{88, 105, 107, 255};
            const SDL_Color selected = dark ? SDL_Color{45, 64, 65, 255} : SDL_Color{222, 232, 225, 255};
            fill({0, 0, Width, Height}, background);
            const std::string title = screen == Screen::Settings ? "设置" : screen == Screen::Highlights ? "我的划线" : screen == Screen::Reader && !chapters.empty() ? chapters[chapterIndex].title :
                screen == Screen::Chapters && !books.empty() ? books[bookIndex].title : "微信读书";
            if (screen != Screen::Reader && screen != Screen::Downloads) {
                draw(screen == Screen::DeleteDownload ? "清理下载" : title, screen == Screen::Shelf ? 64 : 96, 40, titleFont.get(), foreground, 780);
                if (screen != Screen::Logout && screen != Screen::DeleteDownload) draw(screen == Screen::Settings ? "返回" : "设置", 1120, 48, labelFont.get(), foreground, 96);
            }
            if (screen == Screen::Shelf || screen == Screen::Chapters) draw(screen == Screen::Shelf ? "下载管理" : "下载全书", 930, 48, labelFont.get(), foreground, 160);
            if (screen == Screen::Reader) {
                std::string status;
                if (settings.showClock) status = clockText;
                if (settings.showBattery && batteryAvailable) status += (status.empty() ? "" : "    ") + std::string("电量 ") + std::to_string(battery) + "%";
                if (narrating) status += narrationPaused ? "    AI 听书已暂停" : speech.waiting() ? "    AI 语音合成中" : "    AI 语音朗读";
                if (narrating) status += " " + std::to_string(settings.speechSpeed / 100.).substr(0, 4) + "x";
                if (narrating && !speech.waiting() && !speech.hasTimings()) status += " 无同步字幕";
                if (!narrating && settings.autoPageSeconds) status += "    自动翻页 " + std::to_string(settings.autoPageSeconds) + "秒";
                const auto seconds = (ledger ? ledger->pending() : 0) + readingTime.pendingSeconds();
                const auto state = reporting.valid() ? SyncState::Sending : !syncError.empty() ? SyncState::Failed : seconds ? SyncState::Pending : SyncState::Saved;
                drawReaderHeader(renderer, title, status, positionLabel(),
                    seconds, state, dark, titleFont.get(), labelFont.get(), smallFont.get());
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
                    {"正文字体", settings.font == 0 ? "思源黑体" : settings.font == 1 ? "思源宋体" : "系统字体"}, {"字号", std::to_string(fontSize)},
                    {"页边距", settings.sideMargin == 96 ? "标准" : settings.sideMargin == 64 ? "窄" : "极窄"},
                    {"进度显示", !settings.showProgress ? "关闭" : settings.showPageNumbers ? "全书页数" : "百分比"}, {"显示当前时间", settings.showClock ? "开" : "关"},
                    {"显示剩余电量", settings.showBattery ? "开" : "关"}, {"显示阅读按键提示", settings.showHelp ? "开" : "关"},
                    {"阅读主题", dark ? "夜间" : "日间"},
                    {"日间背景", settings.background == 0 ? "纸白" : settings.background == 1 ? "素白" : settings.background == 2 ? "浅绿" : "雾蓝"},
                    {"自动翻页间隔", settings.autoPageSeconds ? std::to_string(settings.autoPageSeconds) + " 秒" : "关闭"},
                    {"AI 听书", !narrating ? "开始" : narrationPaused ? "继续" : "暂停"},
                    {"听书语速", std::to_string(settings.speechSpeed) + "%"},
                    {"听书结束", settings.sleepMinutes == -1 ? "听完本章" : settings.sleepMinutes ? std::to_string(settings.sleepMinutes) + " 分钟后" : "手动停止"}};
                const auto firstSetting = settingSelection / 8 * 8;
                for (size_t i = firstSetting; i < std::min(firstSetting + 8, rows.size()); ++i) {
                    const int y = 154 + static_cast<int>(i - firstSetting) * 57;
                    if (i == settingSelection) fill({80, y, 1120, 51}, selected);
                    draw(rows[i].first, 100, y + 10, labelFont.get(), foreground, 660);
                    draw(rows[i].second, 870, y + 10, labelFont.get(), foreground, 300);
                }
                help = "上下 选择    A/左右 修改    B 返回    按下左摇杆 返回";
            } else if (screen == Screen::Highlights) {
                draw(highlightStatus.empty() ? "Switch 划线保存在本机 · 微信划线来自云端" : highlightStatus, 96, 94, labelFont.get(), muted);
                const auto first = highlightSelection / 5 * 5;
                for (size_t i = first; i < std::min(first + 5, highlights.size()); ++i) {
                    const int y = 158 + static_cast<int>(i - first) * 88;
                    if (i == highlightSelection) fill({80, y, 1120, 80}, selected);
                    std::string preview = highlights[i].text;
                    if (preview.size() > 180) { size_t end = 180; while ((static_cast<unsigned char>(preview[end]) & 0xc0) == 0x80) --end; preview.resize(end); }
                    draw(preview, 100, y + 4, labelFont.get(), foreground, 1060);
                    draw(highlights[i].local ? "Switch 本机" : "微信读书", 100, y + 42, smallFont.get(), muted);
                }
                if (highlights.empty()) draw("暂无划线，阅读时按 X 选择文字", 96, 240, bodyFont.get(), muted);
                help = "上下 选择  A 跳转  X 同步  Y 删除本机划线  B 返回";
            } else if (screen == Screen::Downloads) {
                drawDownloads(renderer, downloads, downloadSelection, downloading.valid() ? downloadId : "", dark, titleFont.get(), labelFont.get(), smallFont.get());
            } else if (screen == Screen::DeleteDownload) {
                if (downloadSelection < downloads.size()) draw("清理《" + downloads[downloadSelection].book.title + "》的下载？", 96, 238, bodyFont.get(), foreground, 1088);
                draw("删除正文、样式与图片；保留书架、阅读位置和待同步时长。", 96, 310, labelFont.get(), muted, 1088);
                draw("A 确认清理", 96, 671, labelFont.get(), muted);
                draw("B 取消", 680, 671, labelFont.get(), muted);
            } else if (screen == Screen::Logout) {
                draw("退出当前微信读书账号？", 96, 238, bodyFont.get(), foreground);
                draw("这会清除本机登录凭据，阅读位置仍会保留。", 96, 310, labelFont.get(), muted);
                help = "A 退出登录    B 取消    + 退出应用";
            } else if (screen == Screen::Reader) {
                auto marks = renderedHighlights;
                if (selecting) {
                    const auto first = std::min(selectionAnchor, selectionCursor), last = std::max(selectionAnchor, selectionCursor);
                    marks.push_back({"", "", 0, highlightColor, selectionCharacters[first].first,
                        selectionCharacters[last].first + selectionCharacters[last].second.size(), true});
                }
                drawPage(renderer, pages.at(page), documentFont, foreground, marks, narrating ? speaking : std::pair<size_t, size_t>{});
                help = selecting ? "左右 光标  L/R 快移  Y 起点  ZL/ZR 颜色  A 保存  B 取消" : settings.showHelp ? "L/R 翻页 ↑ 听书/暂停 ↓ 停止 X 划线 B 目录 ZL/ZR 字号/语速" : "";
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
                help = "方向键 选书   A 打开   L/R 翻页   X 搜索   Y 下载   B 清除   ZL 排序   ZR 继续   右摇杆 刷新   - 账号   + 退出";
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
                help = "↑↓ 选择    A 读本章    L/R 翻列表    X 下载全书    B 书架    Y 继续阅读";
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
    speech.stop();
    *paginationCancel = true;
    readingTime.pause();
    if (ledger) readingTime.checkpoint(*ledger);
    if (pagination.valid()) { try { pagination.get(); } catch (const std::exception&) {} }
    stopDownload();
    if (prefetchClient) prefetchClient->cancel();
    api.cancel();
    *coverStop = true;
    if (coverLoad.valid()) { try { coverLoad.get(); } catch (const std::exception&) {} }
    if (reporting.valid()) {
        if (reporting.wait_for(std::chrono::seconds(3)) != std::future_status::ready) reportClient->cancel();
        try { reporting.get(); } catch (const std::exception&) {}
    }
    reportClient.reset();
    try {
        sendTime();
        if (reporting.valid()) {
            if (reporting.wait_for(std::chrono::seconds(3)) != std::future_status::ready) reportClient->cancel();
            reporting.get();
        }
    } catch (const std::exception&) { /* Persisted attempts are reconciled on the next launch. */ }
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
