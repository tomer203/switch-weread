#pragma once
#include "document.hpp"
#include "client.hpp"
#include <SDL.h>
#include <SDL_ttf.h>
#include <functional>
#include <memory>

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
Texture imageTexture(SDL_Renderer* renderer, const std::string& bytes);
std::vector<IPage> layoutDocument(SDL_Renderer* renderer, const IDocument& document, int baseSize, const FontLookup& font);
size_t documentPage(const std::vector<IPage>& pages, size_t offset);
void drawPage(SDL_Renderer* renderer, const IPage& page, const FontLookup& font, SDL_Color color, const std::vector<IHighlight>& highlights = {}, std::pair<size_t, size_t> speaking = {});
void drawBook(SDL_Renderer* renderer, const IBook& book, const Texture& cover, SDL_Rect rect,
    bool selected, bool dark, TTF_Font* font, TTF_Font* small);
}
