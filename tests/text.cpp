// Exercise the actual SDL renderer with both a Latin-only system font and no system font.
#include "okswitch/ui/TextCache.hpp"
#include <iostream>
#include <cstring>
#include <stdexcept>
using okswitch::ui::TextCache;
#define CHECK(expr) do { if(!(expr)) throw std::runtime_error(#expr); } while(false)

int main(int argc,char** argv){
    CHECK(SDL_Init(0)==0&&TTF_Init()==0);
    auto* fallback=TTF_OpenFont("romfs/fonts/OKSwitchCJK.ttf",18);
    CHECK(fallback&&TextCache::coversChinese(fallback)&&!TextCache::coversChinese(nullptr));
    auto* latin=argc>1?TTF_OpenFont(argv[1],18):nullptr;
    if(argc>1)CHECK(latin&&!TextCache::coversChinese(latin));
    auto* surface=SDL_CreateRGBSurfaceWithFormat(0,1280,720,32,SDL_PIXELFORMAT_RGBA32);
    CHECK(surface);
    auto* r=SDL_CreateSoftwareRenderer(surface);
    CHECK(r);
    const auto render=[&](TTF_Font* base){
        TextCache cache(r,base,{fallback},fallback);
        const auto bitmap=[&](const std::string& text){
            SDL_SetRenderDrawColor(r,0,0,0,255);SDL_RenderClear(r);
            cache.draw(text,0,10);
            SDL_RenderPresent(r);
            return std::string(static_cast<char*>(surface->pixels),surface->pitch*60);
        };
        const auto blank=bitmap("");
        CHECK(bitmap("设置")!=blank&&bitmap("设置")!=bitmap("历史")&&bitmap("视频")!=bitmap("频道"));
        const auto frame=bitmap("YouTube · 观看历史 · 1080p");
        const auto before=cache.uploads();
        const Uint64 start=SDL_GetPerformanceCounter();
        for(int i=0;i<120;++i)CHECK(bitmap("YouTube · 观看历史 · 1080p")==frame);
        const auto elapsed=SDL_GetPerformanceCounter()-start;
        CHECK(cache.uploads()==before);
        CHECK(cache.prefix("A中文",cache.width("A中"))==std::string("A中").size());
        CHECK(cache.prefix("片头",0)==0);
        CHECK(cache.width("设置")>0);
        cache.draw("A\xff\x80\xe4" "B",10,40,100);
        const std::string diagnostic(1024*1024,'a');
        const auto oldUploads=cache.uploads();
        cache.draw(diagnostic,5,80,290,true);
        CHECK(cache.uploads()<=oldUploads+2);
        CHECK(cache.width(diagnostic)<=cache.width(std::string(1024,'a'))+32);
        SDL_SetRenderDrawColor(r,0,0,0,255);SDL_RenderClear(r);SDL_RenderPresent(r);
        const auto rows=[&](size_t start){
            return std::string(static_cast<char*>(surface->pixels)+surface->pitch*start,surface->pitch*26);
        };
        const auto emptyRow=rows(0);
        cache.drawLines("读取视频文件失败，当前节点无法连接服务器，请更换节点后重试",0,0,160,2,28);
        SDL_RenderPresent(r);
        CHECK(rows(0)!=emptyRow && rows(28)!=emptyRow && rows(56)==emptyRow);
        for(int i=0;i<400;i++){
            cache.draw("菜单 · 搜索 · 首页 · 观看历史 · 热播剧集 · 频道收藏  "+std::to_string(i),0,110);
            CHECK(cache.entries()<=TextCache::maxLabels&&cache.textureBytes()<=TextCache::maxBytes);
        }
        std::cout<<(base==fallback?"bundled only":"Latin + CJK")<<": 120 repeat frames, 0 extra uploads ("
            <<elapsed*1000.0/SDL_GetPerformanceFrequency()<<" ms including readback), "
            <<cache.entries()<<" entries, "<<cache.textureBytes()<<" bytes\n";
        cache.clear();CHECK(!cache.entries()&&!cache.textureBytes());
    };
    render(fallback);
    if(latin){render(latin);TTF_CloseFont(latin);}
    SDL_DestroyRenderer(r);SDL_FreeSurface(surface);TTF_CloseFont(fallback);
    TTF_Quit();SDL_Quit();
}
