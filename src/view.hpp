#pragma once
#include "document.hpp"
#include "client.hpp"
#include "downloads.hpp"
#include <SDL.h>
#include <SDL_ttf.h>
#include <functional>
#include <memory>
#include <tuple>

namespace weread {
using Texture = std::shared_ptr<SDL_Texture>;
struct IDrawItem {
    std::string text;
    ITextStyle style;
    SDL_Rect rect{};
    Texture image;
    size_t offset = 0;
};
struct IPage { std::vector<IDrawItem> items; size_t offset = 0; };
struct ISpeechPage { std::string text; std::vector<size_t> offsets; };
ISpeechPage speechPage(const IPage& page);
using FontLookup = std::function<TTF_Font*(const ITextStyle&)>;
using FontOpener = std::function<std::shared_ptr<TTF_Font>(int, int, bool)>;
class ReaderFonts {
public:
    explicit ReaderFonts(FontOpener open) : _open(std::move(open)) {}
    TTF_Font* get(int size, int face, const ITextStyle& style);
    void clear() { _fonts.clear(); }
private:
    FontOpener _open;
    std::map<std::tuple<int,int,bool,int>, std::shared_ptr<TTF_Font>> _fonts;
};
struct IGeometry { int left = 96, width = 1088, top = 146, height = 456; };
IGeometry readerGeometry(int sideMargin);
Texture imageTexture(SDL_Renderer* renderer, const std::string& bytes);
std::vector<IPage> layoutDocument(SDL_Renderer* renderer, const IDocument& document, int baseSize, const FontLookup& font,
    const IGeometry& geometry = {});
size_t countDocumentPages(const IDocument& document, int baseSize, const FontLookup& font, const std::function<bool()>& cancelled,
    const IGeometry& geometry = {});
size_t documentPage(const std::vector<IPage>& pages, size_t offset);
void drawPage(SDL_Renderer* renderer, const IPage& page, const FontLookup& font, SDL_Color color, const std::vector<IHighlight>& highlights = {}, std::pair<size_t, size_t> speaking = {});
void drawBook(SDL_Renderer* renderer, const IBook& book, const Texture& cover, SDL_Rect rect,
    bool selected, bool dark, TTF_Font* font, TTF_Font* small);
enum class SyncState { Saved, Pending, Sending, Failed };
struct IReaderStatusLayout { SDL_Rect progress, sync; };
IReaderStatusLayout readerStatusLayout(const std::string& page, int64_t seconds, TTF_Font* label, TTF_Font* small);
void drawSync(SDL_Renderer* renderer, int x, int y, int64_t seconds, SyncState state, bool dark, TTF_Font* font);
void drawReaderHeader(SDL_Renderer* renderer, const std::string& title, const std::string& status,
    const std::string& page, int64_t seconds, SyncState state, bool dark, TTF_Font* heading, TTF_Font* label, TTF_Font* small);
void drawDownloads(SDL_Renderer* renderer, const std::vector<IDownload>& books, size_t selection,
    const std::string& active, bool dark, TTF_Font* heading, TTF_Font* label, TTF_Font* small);
}
