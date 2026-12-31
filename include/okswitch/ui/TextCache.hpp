#pragma once
#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace okswitch::ui {
// Fonts and renderer are borrowed. Clear before changing or destroying them.
// All texture operations run on the UI thread.
class TextCache {
public:
    TextCache(SDL_Renderer* renderer,TTF_Font* primary,std::vector<TTF_Font*> fallbacks,
              TTF_Font* chineseOverride=nullptr);
    static bool coversChinese(TTF_Font* font);
    int width(const std::string& text);
    size_t prefix(const std::string& text,int maxWidth);
    void draw(const std::string& text,int x,int y,int maxWidth=1150,bool fit=false);
    void drawLines(const std::string& text,int x,int y,int maxWidth,int lines,int lineHeight=25);
    void clear();
    size_t textureBytes() const {return bytes_;}
    size_t entries() const {return labels_.size();}
    size_t uploads() const {return uploads_;}
    static constexpr size_t maxBytes=6*1024*1024,maxLabels=256,maxTextures=512;
private:
    struct Glyph {TTF_Font* font;int advance;};
    struct TextureDeleter {void operator()(SDL_Texture* value) const {SDL_DestroyTexture(value);}};
    struct Run {
        std::unique_ptr<SDL_Texture,TextureDeleter> texture;
        int width,height,top;
    };
    struct Label {
        Uint64 lastUse=0;
        int width=0;
        size_t bytes=0;
        std::vector<Run> runs;
    };
    Glyph glyph(Uint32 codepoint);
    Label render(const std::string& text);
    void evict();
    SDL_Renderer* renderer_;
    TTF_Font* primary_;
    std::vector<TTF_Font*> fallbacks_;
    TTF_Font* chineseOverride_;
    std::unordered_map<Uint32,Glyph> glyphs_;
    std::unordered_map<std::string,Label> labels_;
    size_t bytes_=0,textureCount_=0,uploads_=0;
    Uint64 tick_=0;
};
}
