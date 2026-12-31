#include "okswitch/ui/TextCache.hpp"
#include <algorithm>
#include <utility>

namespace okswitch::ui {
namespace {
constexpr Uint32 replacement=0xfffd;
constexpr size_t maxLabelBytes=1024;
std::string bounded(const std::string& text){
    size_t end=maxLabelBytes-3;
    while(end>0&&(text[end]&0xc0)==0x80)--end;
    return text.substr(0,end)+"…";
}
Uint32 nextCodepoint(const std::string& text,size_t& pos){
    Uint32 cp=static_cast<unsigned char>(text[pos++]);
    if(cp<0x80)return cp?cp:replacement;
    unsigned extra=0;
    if(cp>=0xc2&&cp<=0xdf){cp&=0x1f;extra=1;}
    else if(cp>=0xe0&&cp<=0xef){cp&=0x0f;extra=2;}
    else if(cp>=0xf0&&cp<=0xf4){cp&=0x07;extra=3;}
    else return replacement;
    for(unsigned i=0;i<extra;++i){
        if(pos==text.size()||(text[pos]&0xc0)!=0x80)return replacement;
        cp=(cp<<6)|(text[pos++]&0x3f);
    }
    if((extra==2&&cp<0x800)||(extra==3&&cp<0x10000)
        ||cp>0x10ffff||(cp>=0xd800&&cp<=0xdfff))return replacement;
    return cp;
}
}

TextCache::TextCache(SDL_Renderer* renderer,TTF_Font* primary,std::vector<TTF_Font*> fallbacks,
                     TTF_Font* chineseOverride)
    :renderer_(renderer),primary_(primary),fallbacks_(std::move(fallbacks)),chineseOverride_(chineseOverride){}

bool TextCache::coversChinese(TTF_Font* font){
    if(!font)return false;
    // Some substitute system fonts return one notdef square for many characters.
    int previous[6]{};
    int count=0;
    for(Uint32 cp:{0x4e2d,0x6587,0x8bbe,0x7f6e,0x9891,0x8f7d}){
        const int id=TTF_GlyphIsProvided32(font,cp);
        if(!id||std::find(previous,previous+count,id)!=previous+count)return false;
        previous[count++]=id;
    }
    return true;
}
TextCache::Glyph TextCache::glyph(Uint32 cp){
    const auto found=glyphs_.find(cp);
    if(found!=glyphs_.end())return found->second;
    TTF_Font* font=primary_;
    if(chineseOverride_&&cp>=0x3400&&cp<=0x9fff&&TTF_GlyphIsProvided32(chineseOverride_,cp)){
        font=chineseOverride_;
    }else if(!TTF_GlyphIsProvided32(font,cp)){
        for(auto* candidate:fallbacks_){
            if(TTF_GlyphIsProvided32(candidate,cp)){font=candidate;break;}
        }
    }
    int advance=0;
    if(TTF_GlyphMetrics32(font,cp,nullptr,nullptr,nullptr,nullptr,&advance)!=0)
        advance=TTF_FontHeight(font)/2;
    if(glyphs_.size()>=8192)glyphs_.clear();
    const Glyph result{font,advance};
    glyphs_.emplace(cp,result);
    return result;
}
int TextCache::width(const std::string& text){
    if(!primary_)return 0;
    if(text.size()>maxLabelBytes)return width(bounded(text));
    int total=0;
    for(size_t i=0;i<text.size();)
        total+=glyph(nextCodepoint(text,i)).advance;
    return total;
}
size_t TextCache::prefix(const std::string& text,int maxWidth){
    if(!primary_||maxWidth<=0)return 0;
    int total=0;
    for(size_t i=0;i<text.size();){
        const auto start=i;
        total+=glyph(nextCodepoint(text,i)).advance;
        if(total>maxWidth)return start;
    }
    return text.size();
}
TextCache::Label TextCache::render(const std::string& text){
    Label label;
    const SDL_Color color{240,240,240,255};
    TTF_Font* current=primary_;
    std::string run;
    int runWidth=0;
    const auto flush=[&]{
        if(run.empty())return;
        SDL_Surface* surface=TTF_RenderUTF8_Blended(current,run.c_str(),color);
        run.clear();runWidth=0;
        if(!surface)return;
        auto* texture=SDL_CreateTextureFromSurface(renderer_,surface);
        if(texture){
            SDL_SetTextureScaleMode(texture,SDL_ScaleModeLinear);
            label.runs.push_back({std::unique_ptr<SDL_Texture,TextureDeleter>(texture),
                surface->w,surface->h,TTF_FontAscent(primary_)-TTF_FontAscent(current)});
            label.width+=surface->w;
            label.bytes+=static_cast<size_t>(surface->w)*surface->h*4;
            ++uploads_;
        }
        SDL_FreeSurface(surface);
    };
    for(size_t i=0;i<text.size();){
        const size_t start=i;
        const auto cp=nextCodepoint(text,i);
        const auto info=glyph(cp);
        // Long titles and URLs must not exceed the GPU's maximum texture width.
        if(current!=info.font||runWidth+info.advance>1920)flush();
        current=info.font;runWidth+=info.advance;
        if(cp==replacement)run+="\xef\xbf\xbd";
        else run.append(text,start,i-start);
    }
    flush();
    return label;
}
void TextCache::evict(){
    const auto oldest=std::min_element(labels_.begin(),labels_.end(),[](const auto& a,const auto& b){
        return a.second.lastUse<b.second.lastUse;
    });
    bytes_-=oldest->second.bytes;
    textureCount_-=oldest->second.runs.size();
    labels_.erase(oldest);
}
void TextCache::drawLines(const std::string& text,int x,int y,int maxWidth,int lines,int lineHeight){
    if(lines<=0||maxWidth<=0||text.empty())return;
    if(text.size()>maxLabelBytes)return drawLines(bounded(text),x,y,maxWidth,lines,lineHeight);
    size_t offset=0;
    for(int line=0;line<lines&&offset<text.size();++line){
        const auto rest=text.substr(offset);
        const size_t count=prefix(rest,maxWidth);
        if(line==lines-1||count==0||count==rest.size()){
            draw(rest,x,y,maxWidth,true);
            break;
        }
        draw(rest.substr(0,count),x,y,maxWidth,true);
        offset+=count;
        while(offset<text.size()&&text[offset]==' ')++offset;
        y+=lineHeight;
    }
}
void TextCache::draw(const std::string& input,int x,int y,int maxWidth,bool fit){
    if(input.empty()||maxWidth<=0||!renderer_||!primary_)return;
    // Cap work before constructing textures. A large server-side diagnostic
    // must not allocate one texture for every alternating font on every frame.
    if(input.size()>maxLabelBytes)return draw(bounded(input),x,y,maxWidth,fit);
    std::string shortened;
    if(fit && input.size()>static_cast<size_t>(maxWidth/24)){
        // A 75% minimum scale keeps a long title legible at 720p.
        const int limit=maxWidth+maxWidth/3;
        if(prefix(input,limit)<input.size()){
            const int dots=glyph(0x2026).advance;
            shortened=input.substr(0,prefix(input,limit-dots))+"…";
        }
    }
    const auto& text=shortened.empty()?input:shortened;
    auto found=labels_.find(text);
    Label temporary;
    if(found==labels_.end()){
        temporary=render(text);
        if(temporary.runs.empty())return;
        if(temporary.bytes<=maxBytes&&temporary.runs.size()<=maxTextures){
            while(labels_.size()>=maxLabels||bytes_+temporary.bytes>maxBytes
                  ||textureCount_+temporary.runs.size()>maxTextures)evict();
            bytes_+=temporary.bytes;textureCount_+=temporary.runs.size();
            found=labels_.emplace(text,std::move(temporary)).first;
        }
    }
    auto& label=found==labels_.end()?temporary:found->second;
    label.lastUse=++tick_;
    const double scale=fit&&label.width>maxWidth?double(maxWidth)/label.width:1.0;
    int offset=0;
    for(const auto& run:label.runs){
        const int left=int(offset*scale);
        if(left>=maxWidth)break;
        offset+=run.width;
        const int right=int(offset*scale);
        if(right<=left)continue;
        const SDL_Rect source{0,0,fit?run.width:std::min(run.width,maxWidth-left),run.height};
        const SDL_Rect target{x+left,y+int(run.top*scale),std::min(right,maxWidth)-left,
            std::max(1,int(run.height*scale))};
        SDL_RenderCopy(renderer_,run.texture.get(),&source,&target);
    }
}
void TextCache::clear(){
    labels_.clear();glyphs_.clear();bytes_=textureCount_=0;
}
}
