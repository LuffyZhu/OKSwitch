#include <switch.h>
#include <cerrno>
#include <jansson.h>
#include <sys/stat.h>
#include "okswitch/config/JsonStore.hpp"
#include "okswitch/media/PlaybackHistory.hpp"
#include "okswitch/media/YouTubeHistory.hpp"
#include "okswitch/media/YouTubeRecovery.hpp"
#include "okswitch/media/VideoPlayer.hpp"
#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <curl/curl.h>
#include <png.h>
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
}
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <ctime>
#include <iterator>
#include <string>
#include <optional>
#include <vector>
#include "okswitch/cloud/QuarkProvider.hpp"
#include "okswitch/cloud/QuarkLogin.hpp"
#include "okswitch/cloud/BaiduProvider.hpp"
#include "okswitch/cloud/BaiduLogin.hpp"
#include "okswitch/cloud/BaiduPlaybackLoader.hpp"
#include "okswitch/cloud/CloudLineLoader.hpp"
#include "okswitch/media/MediaSource.hpp"
#include "okswitch/media/SearchIndex.hpp"
#include "okswitch/media/Huangguo.hpp"
#include "okswitch/media/CatalogLoader.hpp"
#include "okswitch/media/DetailLoader.hpp"
#include "okswitch/media/FootballProvider.hpp"
#include "okswitch/media/MiguSportsProvider.hpp"
#include "okswitch/media/MiguScheduleLoader.hpp"
#include "okswitch/media/MiguClipsLoader.hpp"
#include "okswitch/media/MiguPlaybackLoader.hpp"
#include "okswitch/media/MiguLogin.hpp"
#include "okswitch/media/CctvLiveProvider.hpp"
#include "okswitch/media/SearchLoader.hpp"
#include "okswitch/media/YouTubeProvider.hpp"
#include "okswitch/media/SourceConfigLoader.hpp"
#include "okswitch/net/HttpClient.hpp"
#include "okswitch/net/OnlineUpdater.hpp"
#include "okswitch/net/LanTextInput.hpp"
#include "okswitch/net/TrojanSubscription.hpp"
#include "okswitch/net/NodeSelector.hpp"
#include "okswitch/cloud/qrcodegen.h"
#include "okswitch/ui/PosterCache.hpp"
#include "okswitch/ui/TextCache.hpp"
using namespace okswitch;
namespace {
SDL_Texture* bundledPng(SDL_Renderer* renderer,const char* path,
    SDL_Rect crop={0,0,0,0},int outputWidth=0,int outputHeight=0){
    png_image image{};image.version=PNG_IMAGE_VERSION;
    if(!png_image_begin_read_from_file(&image,path))return nullptr;
    image.format=PNG_FORMAT_RGBA;
    std::vector<unsigned char> pixels(PNG_IMAGE_SIZE(image));
    if(!png_image_finish_read(&image,nullptr,pixels.data(),0,nullptr)){
        png_image_free(&image);return nullptr;
    }
    const int imageWidth=static_cast<int>(image.width),imageHeight=static_cast<int>(image.height);
    if(crop.w<=0||crop.h<=0||crop.x<0||crop.y<0||crop.x+crop.w>imageWidth||crop.y+crop.h>imageHeight)
        crop={0,0,imageWidth,imageHeight};
    const unsigned char* source=pixels.data()+(crop.y*imageWidth+crop.x)*4;
    int width=crop.w,height=crop.h,stride=imageWidth*4;
    std::vector<unsigned char> reduced;
    if(outputWidth>0&&outputHeight>0){
        // Area sampling needs premultiplied colors; the official PNG stores
        // white RGB under transparent pixels, which otherwise makes a halo.
        for(int y=0;y<height;++y)for(int x=0;x<width;++x){
            auto* pixel=pixels.data()+((crop.y+y)*imageWidth+crop.x+x)*4;
            for(int channel=0;channel<3;++channel)
                pixel[channel]=static_cast<unsigned char>((pixel[channel]*pixel[3]+127)/255);
        }
        reduced.resize(static_cast<size_t>(outputWidth)*outputHeight*4);
        SwsContext* scaler=sws_getContext(width,height,AV_PIX_FMT_RGBA,outputWidth,outputHeight,
            AV_PIX_FMT_RGBA,SWS_AREA,nullptr,nullptr,nullptr);
        if(!scaler){png_image_free(&image);return nullptr;}
        const uint8_t* input[]={source};const int inputStride[]={stride};
        uint8_t* output[]={reduced.data()};const int outputStride[]={outputWidth*4};
        const int lines=sws_scale(scaler,input,inputStride,0,height,output,outputStride);
        sws_freeContext(scaler);
        if(lines!=outputHeight){png_image_free(&image);return nullptr;}
        for(size_t i=0;i<reduced.size();i+=4){
            const unsigned alpha=reduced[i+3];
            for(int channel=0;channel<3;++channel)
                reduced[i+channel]=alpha?static_cast<unsigned char>(std::min(255u,
                    (static_cast<unsigned>(reduced[i+channel])*255+alpha/2)/alpha)):0;
        }
        source=reduced.data();width=outputWidth;height=outputHeight;stride=outputWidth*4;
    }
    SDL_Texture* texture=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_STATIC,width,height);
    if(texture&&SDL_UpdateTexture(texture,nullptr,source,stride)!=0){
        SDL_DestroyTexture(texture);texture=nullptr;
    }
    if(texture){
        SDL_SetTextureBlendMode(texture,SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(texture,SDL_ScaleModeLinear);
    }
    png_image_free(&image);return texture;
}
constexpr const char* defaultSourceUrl="";
constexpr const char* settingsPath="sdmc:/switch/OKSwitch/settings.json";
std::string installedNroPath(const char* runningPath){
    if(runningPath){
        const std::string active=runningPath;
        if(active=="sdmc:/switch/OKSwitch.nro"||active=="sdmc:/switch/OKSwitch/OKSwitch.nro")return active;
    }
    for(const char* path:{"sdmc:/switch/OKSwitch.nro","sdmc:/switch/OKSwitch/OKSwitch.nro"}){
        FILE* file=std::fopen(path,"rb");if(file){std::fclose(file);return path;}
    }
    return {};
}
std::string loadYoutubeSubscriptionUrl(const config::Settings& settings){
    auto* value=settings.get("youtubeSubscriptionUrl");
    if(json_is_string(value))return json_string_value(value);
    if(!settings.readable())return {};
    FILE* file=std::fopen("sdmc:/switch/OKSwitch/youtube-subscription.txt","rb");
    if(!file)return {};
    char buffer[2049]{};const size_t count=std::fread(buffer,1,sizeof(buffer)-1,file);
    std::fclose(file);
    std::string url(buffer,count);const size_t end=url.find_first_of("\r\n\t ");
    if(end!=std::string::npos)url.resize(end);
    return url.rfind("https://",0)==0?url:"";
}
std::vector<std::string> loadLiveFavorites(const config::Settings& settings){
    std::vector<std::string> ids;
    auto* entries=settings.get("liveFavorites");
    for(size_t i=0;i<json_array_size(entries);++i)
        ids.emplace_back(json_string_value(json_array_get(entries,i)));
    return ids;
}
bool saveLiveFavorites(config::Settings& settings,const std::vector<std::string>& ids){
    json_t* entries=json_array();if(!entries)return false;
    for(const auto& id:ids)if(json_array_append_new(entries,json_string(id.c_str()))!=0){
        json_decref(entries);return false;
    }
    return settings.set("liveFavorites",entries);
}
struct SubscriptionBoot {
    net::HttpClient* http=nullptr;
    net::TrojanSocksProxy* proxy=nullptr;
    media::YouTubeProvider* youtube=nullptr;
    std::string url;
    size_t index=0,resolvedIndex=SIZE_MAX;
    std::string savedName,name,error;
    std::atomic<bool> done{false};
    SDL_Thread* thread=nullptr;
};
int subscriptionBootEntry(void* pointer){
    auto& boot=*(SubscriptionBoot*)pointer;
    std::vector<net::TrojanNode> nodes;
    if(net::loadTrojanSubscription(*boot.http,boot.url,nodes,boot.error)){
        auto choice=net::savedNodeIndex(nodes,boot.index,boot.savedName);
        if(!choice)boot.error="原节点已移除或名称重复，请重新选择";
        else if(boot.proxy->start(nodes[*choice],boot.error)){
            if(probeYoutubeProxy(*boot.http,boot.proxy->proxyUrl(),boot.error)){
                boot.resolvedIndex=*choice;
                boot.name=nodes[*choice].name;
                boot.youtube->setProxy(boot.proxy->proxyUrl());
            }else boot.proxy->stop();
        }
    }
    boot.done.store(true);return 0;
}
struct SubscriptionFetch {
    net::HttpClient* http=nullptr;
    std::string url,error;
    std::vector<net::TrojanNode> nodes;
    std::atomic<bool> cancel{false},done{false};
};
int subscriptionFetchEntry(void* pointer){
    auto& fetch=*(SubscriptionFetch*)pointer;
    net::loadTrojanSubscription(*fetch.http,fetch.url,fetch.nodes,fetch.error,&fetch.cancel);
    fetch.done.store(true);return 0;
}
bool hasSavedLogin(const char* path){FILE* file=std::fopen(path,"rb");if(!file)return false;std::fclose(file);return true;}
SDL_Texture* miguQrTexture(SDL_Renderer* renderer,const std::vector<unsigned char>& jpeg){
    if(jpeg.empty()||jpeg.size()>1024*1024)return nullptr;
    const AVCodec* codec=avcodec_find_decoder(AV_CODEC_ID_MJPEG);
    AVCodecContext* context=codec?avcodec_alloc_context3(codec):nullptr;
    AVFrame* frame=av_frame_alloc();AVPacket* packet=av_packet_alloc();SDL_Texture* texture=nullptr;
    std::vector<unsigned char> padded(jpeg.begin(),jpeg.end());padded.resize(jpeg.size()+AV_INPUT_BUFFER_PADDING_SIZE,0);
    if(context&&frame&&packet){packet->data=padded.data();packet->size=(int)jpeg.size();
        if(avcodec_open2(context,codec,nullptr)>=0&&avcodec_send_packet(context,packet)>=0&&avcodec_receive_frame(context,frame)>=0
            &&frame->width>0&&frame->height>0&&frame->width<=2048&&frame->height<=2048){
            std::vector<unsigned char> rgba((size_t)frame->width*frame->height*4);
            SwsContext* sws=sws_getContext(frame->width,frame->height,(AVPixelFormat)frame->format,frame->width,frame->height,AV_PIX_FMT_RGBA,SWS_BILINEAR,nullptr,nullptr,nullptr);
            if(sws){uint8_t* dst[]={rgba.data()};int stride[]={frame->width*4};
                if(sws_scale(sws,frame->data,frame->linesize,0,frame->height,dst,stride)==frame->height){texture=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_STATIC,frame->width,frame->height);if(texture)SDL_UpdateTexture(texture,nullptr,rgba.data(),stride[0]);}
                sws_freeContext(sws);}
        }
    }
    av_packet_free(&packet);av_frame_free(&frame);avcodec_free_context(&context);return texture;
}
using media::searchKey;
using media::searchScore;
bool naturalNameLess(const std::string& left,const std::string& right){
    size_t a=0,b=0;
    while(a<left.size()&&b<right.size()){
        const unsigned char ca=left[a],cb=right[b];
        if(std::isdigit(ca)&&std::isdigit(cb)){
            size_t ae=a,be=b;while(a<left.size()&&std::isdigit((unsigned char)left[a]))++a;while(b<right.size()&&std::isdigit((unsigned char)right[b]))++b;
            size_t az=ae,bz=be;while(az<a&&left[az]=='0')++az;while(bz<b&&right[bz]=='0')++bz;
            const size_t al=a-az,bl=b-bz;if(al!=bl)return al<bl;const int number=left.compare(az,al,right,bz,bl);if(number!=0)return number<0;if(a-ae!=b-be)return a-ae<b-be;continue;
        }
        const unsigned char la=ca<128?(unsigned char)std::tolower(ca):ca,lb=cb<128?(unsigned char)std::tolower(cb):cb;
        if(la!=lb)return la<lb;
        ++a;++b;
    }
    return left.size()<right.size();
}
void sortCloudEntries(std::vector<cloud::CloudEntry>& items){std::stable_sort(items.begin(),items.end(),[](const auto& a,const auto& b){if(a.type!=b.type)return a.type==cloud::EntryType::Directory;return naturalNameLess(a.name,b.name);});}
int parsedEpisodeNumber(const std::string& name){
    const size_t chinese=name.find("第");
    if(chinese!=std::string::npos){size_t p=chinese+std::string("第").size(),begin=p;while(p<name.size()&&std::isdigit((unsigned char)name[p]))++p;if(p>begin&&name.compare(p,std::string("集").size(),"集")==0)return std::atoi(name.substr(begin,p-begin).c_str());}
    std::string upper=name;std::transform(upper.begin(),upper.end(),upper.begin(),[](unsigned char c){return c<128?(char)std::toupper(c):(char)c;});
    for(size_t p=0;p+1<upper.size();++p)if(upper[p]=='E'&&std::isdigit((unsigned char)upper[p+1])
        &&(p==0||!std::isalpha((unsigned char)upper[p-1]))){size_t end=p+1;while(end<upper.size()&&std::isdigit((unsigned char)upper[end]))++end;return std::atoi(upper.substr(p+1,end-p-1).c_str());}
    // A bare number is only an episode when it is a separate filename token.
    // Resolution labels such as 4K, 1080P and H264 must not become episode 4.
    for(size_t p=0;p<upper.size();){if(!std::isdigit((unsigned char)upper[p])){++p;continue;}size_t begin=p;while(p<upper.size()&&std::isdigit((unsigned char)upper[p]))++p;const int value=std::atoi(upper.substr(begin,p-begin).c_str());const char after=p<upper.size()?upper[p]:'\0';const char before=begin>0?upper[begin-1]:'\0';if(value>0&&value<1000&&!std::isalnum((unsigned char)before)&&!std::isalnum((unsigned char)after))return value;}
    return 0;
}
std::string episodeLabel(const std::string& name,size_t fallback){
    const int number=parsedEpisodeNumber(name);
    return "第"+std::to_string(number>0?number:fallback)+"集";
}
int episodeNumberFromName(const std::string& name){
    return parsedEpisodeNumber(name);
}
std::vector<std::string> summaryLines(const std::string& value,size_t width=50){
    std::vector<std::string> lines;std::string line;size_t count=0;
    for(size_t pos=0;pos<value.size();){
        unsigned char c=value[pos];size_t len=c<128?1:(c<224?2:(c<240?3:4));
        len=std::min(len,value.size()-pos);
        if(c=='\n'){lines.push_back(line);line.clear();count=0;++pos;continue;}
        if(c!='\r'){line+=value.substr(pos,len);++count;}
        pos+=len;
        if(count>=width){lines.push_back(line);line.clear();count=0;}
    }
    if(!line.empty())lines.push_back(line);
    if(lines.empty())lines.push_back("暂无简介");
    return lines;
}
const char* favoritesPath="sdmc:/switch/OKSwitch/favorites.json";
const char* searchHistoryPath="sdmc:/switch/OKSwitch/search-history.json";
bool loadSearchHistory(std::vector<std::string>& items){
    auto* root=config::loadJson(searchHistoryPath,JSON_ARRAY,[](const json_t* entries){
        for(size_t i=0;i<json_array_size(entries);++i)if(!json_is_string(json_array_get(entries,i)))return false;
        return true;
    });
    if(!root)return false;
    for(size_t i=0;i<json_array_size(root)&&items.size()<6;++i){json_t* value=json_array_get(root,i);if(json_is_string(value)&&json_string_length(value)>0)items.emplace_back(json_string_value(value));}
    json_decref(root);return true;
}
bool saveSearchHistory(const std::vector<std::string>& items){
    json_t* root=json_array();if(!root)return false;
    for(const auto& item:items)if(json_array_append_new(root,json_string(item.c_str()))!=0){
        json_decref(root);return false;
    }
    const bool saved=config::saveJson(searchHistoryPath,root);
    json_decref(root);return saved;
}
bool loadFavorites(std::vector<media::SearchResult>& items){
    auto* root=config::loadJson(favoritesPath,JSON_ARRAY,[](const json_t* entries){
        for(size_t i=0;i<json_array_size(entries);++i){
            auto* row=json_array_get(entries,i);
            if(!json_string_length(json_object_get(row,"title"))||!json_string_length(json_object_get(row,"url")))return false;
        }
        return true;
    });
    if(!root)return false;
    bool valid=true;
    for(size_t i=0;i<json_array_size(root);++i){
        json_t* item=json_array_get(root,i);
        auto string=[&](const char* key)->std::string{json_t* v=json_object_get(item,key);return json_is_string(v)?json_string_value(v):"";};
        media::SearchResult result;result.title=string("title");result.detailUrl=string("url");
        result.posterUrl=string("poster");result.sourceName=string("source");result.status=string("status");
        if(result.title.empty()||result.detailUrl.empty()){valid=false;break;}
        items.push_back(std::move(result));
    }
    json_decref(root);if(!valid)items.clear();return valid;
}
bool saveFavorites(const std::vector<media::SearchResult>& items){
    json_t* root=json_array();if(!root)return false;
    for(const auto& item:items){
        json_t* row=json_pack("{s:s,s:s,s:s,s:s,s:s}","title",item.title.c_str(),"url",item.detailUrl.c_str(),
            "poster",item.posterUrl.c_str(),"source",item.sourceName.c_str(),"status",item.status.c_str());
        if(!row||json_array_append_new(root,row)!=0){json_decref(root);return false;}
    }
    const bool saved=config::saveJson(favoritesPath,root,config::BackupMode::Current);
    json_decref(root);return saved;
}

enum class View { Browse, SearchHome, Search, Shares, Files, History, Favorites };
enum class CloudKind { Quark, Baidu, Guazi };
bool keyboard(std::string&out,const char*header,const char*guide){SwkbdConfig c{};if(R_FAILED(swkbdCreate(&c,0)))return false;swkbdConfigMakePresetDefault(&c);swkbdConfigSetHeaderText(&c,header);swkbdConfigSetGuideText(&c,guide);swkbdConfigSetStringLenMax(&c,500);if(!out.empty())swkbdConfigSetInitialText(&c,out.c_str());char b[2048]{};Result rc=swkbdShow(&c,b,sizeof(b));swkbdClose(&c);if(R_FAILED(rc)||!b[0])return false;out=b;return true;}
std::string cleanUrl(const std::string&v){size_t p=v.find("http");if(p==std::string::npos)return v;size_t e=v.find_first_of(" \r\n\t",p);return v.substr(p,e==std::string::npos?v.size()-p:e-p);}
std::string upperAscii(std::string value){for(char& c:value)if(c>='a'&&c<='z')c-=32;return value;}
std::string sourceDisplayLabel(const std::string& value,bool live=false){
    std::string clean;
    for(size_t i=0;i<value.size();){
        const size_t start=i;
        Uint32 cp=static_cast<unsigned char>(value[i++]);int extra=0;
        if(cp>=0xC2&&cp<=0xDF){cp&=0x1F;extra=1;}
        else if(cp>=0xE0&&cp<=0xEF){cp&=0x0F;extra=2;}
        else if(cp>=0xF0&&cp<=0xF4){cp&=0x07;extra=3;}
        else if(cp>=0x80){continue;}
        bool valid=true;
        for(int j=0;j<extra;++j){if(i>=value.size()||(static_cast<unsigned char>(value[i])&0xC0)!=0x80){valid=false;break;}cp=(cp<<6)|(static_cast<unsigned char>(value[i++])&0x3F);}
        if(valid&&(cp<0x80||(cp>=0x3400&&cp<=0x9FFF)))clean.append(value,start,i-start);
    }
    while(!clean.empty()&&clean.front()==' ')clean.erase(clean.begin());
    while(!clean.empty()&&clean.back()==' ')clean.pop_back();
    return live?"◎ "+clean:clean;
}
std::string findResolution(const std::string& value){
    const std::string upper=upperAscii(value);
    for(const char* mark:{"2160P","1080P","720P","8K","4K"})if(upper.find(mark)!=std::string::npos)return mark;
    return "未提供";
}
std::string findFrameRate(const std::string& value){
    const std::string upper=upperAscii(value);
    for(const char* mark:{"120FPS","120HZ","60FPS","60HZ","50FPS","50HZ","30FPS","30HZ","25FPS","25HZ","24FPS","24HZ"})
        if(upper.find(mark)!=std::string::npos)return mark;
    return "未提供";
}
}
int main(int argc,char** argv){
if(argc==4&&std::string(argv[1])=="--apply-update"){
    std::string error;
    const bool installed=net::OnlineUpdater::applyStaged(argv[0],argv[2],argv[3],error);
    const char* errorPath="sdmc:/switch/OKSwitch/update-error.txt";
    if(installed)std::remove(errorPath);
    else if(FILE* file=std::fopen(errorPath,"wb")){
        std::fwrite(error.data(),1,error.size(),file);
        std::fclose(file);
    }
    // This copy is running from *.update.nro, so the installed path is no
    // longer in use. Return to the loader before opening the installed copy.
    if(envHasNextLoad()&&R_SUCCEEDED(envSetNextLoad(argv[2],argv[2])))return installed?0:1;
    return 1;
}
const bool appletMode=appletGetAppletType()!=AppletType_Application;
if(SDL_Init(SDL_INIT_VIDEO|(appletMode?0:SDL_INIT_AUDIO))<0)return 1;
if(TTF_Init()!=0){SDL_Quit();return 1;}
const bool romfsReady=R_SUCCEEDED(romfsInit());
const bool plReady=R_SUCCEEDED(plInitialize(PlServiceType_User));
const auto sharedFont=[&](PlSharedFontType type)->TTF_Font*{
    PlFontData data{};
    if(!plReady||R_FAILED(plGetSharedFontByType(&data,type))||!data.address||!data.size)return nullptr;
    auto* stream=SDL_RWFromConstMem(data.address,(int)data.size);
    return stream?TTF_OpenFontRW(stream,1,18):nullptr;
};
auto* f=sharedFont(PlSharedFontType_Standard);
std::vector<TTF_Font*> fallbackFonts;
for(PlSharedFontType type:{PlSharedFontType_ChineseSimplified,PlSharedFontType_ExtChineseSimplified,
        PlSharedFontType_ChineseTraditional,PlSharedFontType_KO}){
    if(auto* font=sharedFont(type))fallbackFonts.push_back(font);
}
const bool hasChinese=ui::TextCache::coversChinese(f)
    ||std::any_of(fallbackFonts.begin(),fallbackFonts.end(),ui::TextCache::coversChinese);
TTF_Font* bundled=nullptr;
if(romfsReady&&(!f||!hasChinese)){
    bundled=TTF_OpenFont("romfs:/fonts/OKSwitchCJK.ttf",18);
    if(!f)f=bundled;
    else if(bundled)fallbackFonts.insert(fallbackFonts.begin(),bundled);
}
if(!f&&!fallbackFonts.empty()){f=fallbackFonts.front();fallbackFonts.erase(fallbackFonts.begin());}
const auto closeFonts=[&](){
    for(auto* font:fallbackFonts)TTF_CloseFont(font);
    fallbackFonts.clear();
    if(f)TTF_CloseFont(f);
    if(plReady)plExit();
    TTF_Quit();
    if(romfsReady)romfsExit();
};
if(!f){closeFonts();SDL_Quit();return 1;}
SDL_Window* w=SDL_CreateWindow("OKSwitch",0,0,1280,720,0);
SDL_Renderer* r=w?SDL_CreateRenderer(w,0,SDL_RENDERER_ACCELERATED|SDL_RENDERER_PRESENTVSYNC):nullptr;
if(!r){if(w)SDL_DestroyWindow(w);closeFonts();SDL_Quit();return 1;}
// Even if the primary substitute maps every Han character to a square,
// prefer an actual Simplified Chinese face supplied by the firmware.
TTF_Font* chineseOverride=bundled;
if(!ui::TextCache::coversChinese(f)){
    for(auto* candidate:fallbackFonts){
        if(ui::TextCache::coversChinese(candidate)){chineseOverride=candidate;break;}
    }
}
ui::TextCache uiText(r,f,fallbackFonts,chineseOverride);
if(appletMode){
    padConfigureInput(1,HidNpadStyleSet_NpadStandard);PadState guidePad;padInitializeDefault(&guidePad);
    while(appletMainLoop()){
        padUpdate(&guidePad);
        if(padGetButtonsDown(&guidePad)&(HidNpadButton_A|HidNpadButton_B|HidNpadButton_Plus))break;
        SDL_SetRenderDrawColor(r,18,24,38,255);SDL_RenderClear(r);
        uiText.draw("OKSwitch 需要完整内存模式",340,68,630,true);
        uiText.draw("从相册打开属于 Applet 模式，视频播放可能闪退。请按下面步骤重新启动。",180,125,940,true);
        const char* labels[]={"返回桌面","按住 R 打开游戏","选择 OKSwitch"};
        const char* details[]={"按 HOME 键","保持按住 R，启动任意游戏","在 hbmenu 中按 A 打开"};
        const int phase=(SDL_GetTicks()/1000)%3;
        for(int i=0;i<3;++i){
            SDL_Rect card{80+i*400,230,340,220};
            SDL_SetRenderDrawColor(r,i==phase?45:29,i==phase?150:48,i==phase?120:68,255);SDL_RenderFillRect(r,&card);
            uiText.draw(std::to_string(i+1),card.x+145,260,60,true);
            uiText.draw(labels[i],card.x+35,325,270,true);
            uiText.draw(details[i],card.x+18,380,305,true);
            if(i<2)uiText.draw("→",card.x+354,325,42,true);
        }
        uiText.draw("也可以安装桌面入口，以后直接从桌面启动。",335,510,680,true);
        uiText.draw("A / B / + 退出指引",495,606,300,true);
        SDL_RenderPresent(r);SDL_Delay(16);
    }
    uiText.clear();SDL_DestroyRenderer(r);SDL_DestroyWindow(w);
    closeFonts();SDL_Quit();return 0;
}
SDL_Texture* youtubeLogo=romfsReady?bundledPng(r,"romfs:/images/youtube-logo.png",
    {204,141,1294,289},179,40):nullptr;
SDL_Texture* heartEmoji=romfsReady?bundledPng(r,"romfs:/images/emoji-1f493.png"):nullptr;
SDL_Texture* boomEmoji=romfsReady?bundledPng(r,"romfs:/images/emoji-1f4a5.png"):nullptr;
SDL_Texture* sparkleEmoji=romfsReady?bundledPng(r,"romfs:/images/emoji-1f387.png"):nullptr;
SDL_Texture* melonEmoji=romfsReady?bundledPng(r,"romfs:/images/emoji-1f349.png"):nullptr;
bool netReady=R_SUCCEEDED(socketInitializeDefault());if(netReady){curl_global_init(CURL_GLOBAL_DEFAULT);avformat_network_init();}
const bool dockedMode=appletGetOperationMode()==AppletOperationMode_Console;
config::Settings settings(settingsPath);
auto stringSetting=[&](const char* key){
    const auto* value=settings.get(key);
    return std::string(json_is_string(value)?json_string_value(value):"");
};
auto saveSourceUrl=[&](const std::string& url){return settings.set("sourceUrl",json_string(url.c_str()));};
auto saveYoutubeSubscription=[&](const std::string& url,size_t index,const std::string& name={}){
    return settings.update(json_pack("{s:s,s:I,s:s}","youtubeSubscriptionUrl",url.c_str(),
                                     "youtubeSubscriptionIndex",(json_int_t)index,
                                     "youtubeSubscriptionName",name.c_str()));
};
std::string youtubeProxyUrl=stringSetting("youtubeProxy");
net::HttpClient http;ui::PosterCache posters(http,r);media::YouTubeProvider youtube(http,youtubeProxyUrl,dockedMode?1080:720);media::MediaSource mediaSource(http,[&youtube]{return youtube.currentProxy();});media::CatalogLoader catalogLoader(mediaSource),hotSearchLoader(mediaSource),suggestionLoader(mediaSource);media::DetailLoader detailLoader(mediaSource);media::SearchLoader searchLoader(mediaSource);media::SourceConfigLoader sourceConfigLoader(http);media::FootballProvider football(http);media::MiguSportsProvider migu(http);media::MiguScheduleLoader miguScheduleLoader(http);media::MiguClipsLoader miguClipsLoader(http);bool miguClipsLoading=false;media::MiguPlaybackLoader miguPlaybackLoader(migu);bool miguPlaybackLoading=false;media::MiguClip pendingMiguClip;media::MiguLogin miguLogin(http);migu.setSession(miguLogin.savedSession());media::CctvLiveProvider cctv(http);cloud::QuarkProvider quark(http);cloud::QuarkLogin quarkLogin(http);cloud::BaiduProvider baidu(http);cloud::BaiduLogin baiduLogin(http);cloud::CloudLineLoader cloudLineLoader(quark,baidu);cloud::BaiduPlaybackLoader baiduPlaybackLoader(quark,baidu);bool loginApplied=false,baiduLoginApplied=false,playerFullscreen=false,resourceLoading=false,searchPending=false,lineLoading=false,autoOpenFirstShare=false,autoTryingLines=false;size_t autoTryLine=0,loadingShareIndex=0,pendingLoginLine=SIZE_MAX;Uint32 autoOpenShareAt=0;cloud::LoginView loginView;cloud::BaiduLoginView baiduLoginView;CloudKind activeCloud=CloudKind::Quark,playbackCloud=CloudKind::Quark;cloud::PlaybackSource playbackSource;std::string playbackSourceFileId;std::vector<media::SourceDefinition> sources={{"剧透","https://1.star2.cn","AiNewJuTou","csp_AiNewJuTouGuard"},{"至臻","https://www.miqk.cc","NewZhiZhen","csp_NewZhiZhenGuard"},{"虎斑","http://43.248.128.118:16969","AiNewHuBan","csp_AiNewHuBanGuard"},{"秒播","https://sdapi.e2wu4ht.com","WexGuaZi","csp_WexGuaZiGuard"}};size_t configuredSiteCount=0;bool sourceConfigOnline=false;
auto youtubeTunnel=std::make_unique<net::TrojanSocksProxy>();
sources.push_back({"黄果短剧","https://huangguoai.com","HuangGuoNative","HuangGuoNative"});
SubscriptionBoot subscriptionBoot;
subscriptionBoot.http=&http;subscriptionBoot.proxy=youtubeTunnel.get();subscriptionBoot.youtube=&youtube;
subscriptionBoot.url=loadYoutubeSubscriptionUrl(settings);
subscriptionBoot.savedName=stringSetting("youtubeSubscriptionName");
const auto* subscriptionIndex=settings.get("youtubeSubscriptionIndex");
subscriptionBoot.index=json_is_integer(subscriptionIndex)&&json_integer_value(subscriptionIndex)>=0
    ? static_cast<size_t>(json_integer_value(subscriptionIndex)):SIZE_MAX;
if(netReady&&!subscriptionBoot.url.empty())subscriptionBoot.thread=SDL_CreateThread(subscriptionBootEntry,"youtube-subscription",&subscriptionBoot);
quark.setPreferredMaxHeight(dockedMode&&!appletMode?1080:720);baidu.setPreferredMaxHeight(dockedMode&&!appletMode?1080:720);
struct Category{const char*name;int kind;};std::vector<Category> categories={{"Home",0},{"Hot Movies",1},{"Hot Series",2},{"热播短剧",10},{"Hot Shows",3},{"Movie Filter",4},{"TV Filter",5},{"Movie Rank",6},{"TV Rank",7},{"YouTube",9},{"足球直播",8}};const char*sortCodes[]={"T","U","R","S"};const char*sortNames[]={"General","Recent Hot","Release Time","High Score"};const char*dramaSections[]={"home","ai-duanju","ai-manju","ai-huanlian","ai-mogai","ranks/hot"};const char*dramaSectionNames[]={"推荐","成人短剧","成人漫剧","换脸","魔改","排行"};bool showHuangguo=json_is_true(settings.get("showHuangguo"));size_t dramaSection=0;size_t category=0;int page=1,sortIndex=0;
View view=View::Browse;std::vector<media::SearchResult> browseItems,searchItems;std::vector<std::pair<std::string,std::string>> searchSourceStatus;media::MediaDetail detail;cloud::ShareSession session;std::vector<cloud::CloudEntry> cloudItems;std::vector<std::string> dirs;std::string status=netReady?"Loading recommendations...":"Network failed";size_t selected=0;
enum class YouTubePage { Explore, Subscriptions, Channel, History };
bool youtubeNavFocus=false,youtubeRefreshPending=false;
int youtubeNavSelected=1,youtubeActiveNav=1;media::YouTubeRecovery youtubeRecovery;
YouTubePage youtubePage=YouTubePage::Explore;std::string youtubeChannelId,youtubeChannelName;bool youtubeLoading=false,youtubePlaying=false,youtubeSearchMode=false,youtubeAccountHome=false,youtubeSubscriptionHome=false,youtubeAccountHistory=false,youtubeHomeWaitingForProxy=false;std::string youtubePendingTitle;media::SearchResult youtubePendingItem;
std::vector<media::SearchResult> youtubeQueuedCards;
media::YouTubeHistory youtubeHistory;youtubeHistory.load();
std::vector<std::string> searchHistory,hotSearches;bool searchHistoryReadable=loadSearchHistory(searchHistory),hotSearchLoading=false;
std::string activeSearchKeyword;
media::SearchIndex searchIndex;
const auto& sourceOrder=searchIndex.sources();
const auto& visibleSearch=searchIndex.visible();
std::string searchInput,lastSuggestionQuery;int keyboardRow=0,keyboardCol=0;bool suggestionFocus=false,suggestionLoading=false;size_t suggestionSelected=0;std::vector<std::string> searchSuggestions;Uint32 suggestionDue=0;
int sourceFilter=-1;size_t activeShare=0;std::string detailSource;
media::PlaybackHistory playbackHistory;bool historyReadable=playbackHistory.load();
std::optional<media::PlaybackRecord> pendingHistoryResume;bool autoPlayEpisode=false,playNextFromStart=false;size_t historyLineStart=0,historyLinesTried=0;
std::vector<media::SearchResult> favorites,homeRecommendations;
std::vector<std::string> footballSources={"电视频道","咪咕精选赛事","咪咕中超"};
std::vector<media::CctvChannel> cctvChannels=cctv.channels();
std::vector<std::string> liveFavorites=loadLiveFavorites(settings);
auto liveFavorite=[&](const std::string& id){return std::find(liveFavorites.begin(),liveFavorites.end(),id)!=liveFavorites.end();};
auto sortLiveChannels=[&](){std::stable_sort(cctvChannels.begin(),cctvChannels.end(),[&](const auto& a,const auto& b){return liveFavorite(a.id)&&!liveFavorite(b.id);});};
sortLiveChannels();
auto toggleLiveFavorite=[&](const std::string& id){
    auto updated=liveFavorites;auto it=std::find(updated.begin(),updated.end(),id);
    const bool add=it==updated.end();if(add)updated.push_back(id);else updated.erase(it);
    if(!saveLiveFavorites(settings,updated)){status="频道收藏保存失败";return !add;}
    liveFavorites=std::move(updated);return add;
};
bool cctvChannelFocus=false;std::string liveError;
std::vector<media::FootballMatch> footballMatches;bool footballMatchFocus=false;size_t footballSourceSelected=0;
std::vector<media::MiguMatch> miguMatches;std::vector<media::MiguClip> miguClips;bool miguMatchFocus=false,miguClipFocus=false;size_t miguMatchSelected=0;
std::vector<media::MiguMatch> miguOverview,miguSchedule;
bool miguScheduleFocus=false,miguNoEarlier=false,miguNoLater=false;
Uint32 miguScheduleRetryAt=0,miguRefreshAt=0;
std::string miguTeamId,miguTeamName;bool miguTeamPicker=false;size_t miguTeamSelected=0;
std::vector<std::pair<std::string,std::string>> miguTeams;
auto filteredMiguSchedule=[&](){std::vector<media::MiguMatch> items;for(const auto& match:miguSchedule)if(miguTeamId.empty()||match.homeId==miguTeamId||match.awayId==miguTeamId)items.push_back(match);return items;};
auto sortMiguMatches=[](auto& list){std::stable_sort(list.begin(),list.end(),[](const auto& a,const auto& b){return a.kickoffTime==b.kickoffTime?a.id<b.id:a.kickoffTime<b.kickoffTime;});};
std::vector<media::MiguLiveMatch> miguLiveMatches;bool miguLiveFocus=false;
bool favoritesReadable=loadFavorites(favorites);
auto historyCards=[&](){
    std::vector<const media::PlaybackRecord*> cards;
    for(const auto& record:playbackHistory.items()){
        if(record.item.detailUrl.rfind("okswitch:huangguo:",0)==0)continue;
        if(std::none_of(cards.begin(),cards.end(),[&](const auto* saved){return saved->item.detailUrl==record.item.detailUrl;}))cards.push_back(&record);
    }
    return cards;
};
media::SearchResult detailItem;
    bool summaryOpen=false;size_t summaryScroll=0;bool detailFieldOpen=false;size_t detailFieldScroll=0;std::string detailFieldTitle,detailFieldText;int detailAction=-1;
    struct DetailField{std::string title,text;int y;SDL_Rect button;bool overflow;};
    auto makeDetailFields=[&](){
        std::string tags=detailItem.status;
        if(view==View::Files&&selected<cloudItems.size())tags+=" "+cloudItems[selected].name;
        std::vector<DetailField> fields;
        fields.push_back({"来源标注","来源标注："+findResolution(tags)+" / "+findFrameRate(tags),111,{1145,107,80,27},false});
        fields.push_back({"来源与年份","来源："+sourceDisplayLabel(detailSource)+"    年份："+detail.year,140,{1145,136,80,27},false});
        fields.push_back({"导演","导演："+(detail.director.empty()?std::string("未提供"):detail.director),169,{1145,165,80,27},false});
        fields.push_back({"演员","演员："+(detail.actors.empty()?std::string("未提供"):detail.actors),198,{1145,194,80,27},false});
        for(auto& field:fields)field.overflow=uiText.width(field.text)>645;
        return fields;
    };
auto isFavorite=[&](const std::string& url){return !url.empty()&&std::any_of(favorites.begin(),favorites.end(),[&](const auto& item){return item.detailUrl==url;});};
auto refreshHome=[&](){
    if(category!=0)return;
    browseItems.clear();media::SearchResult historyCard;historyCard.title="最近观看";historyCard.detailUrl="okswitch:history";browseItems.push_back(historyCard);media::SearchResult favoritesCard;favoritesCard.title="收藏";favoritesCard.detailUrl="okswitch:favorites";browseItems.push_back(favoritesCard);browseItems.insert(browseItems.end(),homeRecommendations.begin(),homeRecommendations.end());
};
auto toggleFavorite=[&](){
    if(detailItem.detailUrl.empty()){status="此条目暂无可收藏的详情地址";return;}
    if(!favoritesReadable){status="收藏文件读取失败，未覆盖原文件";return;}
    auto updated=favorites;
    auto found=std::find_if(updated.begin(),updated.end(),[&](const auto& item){return item.detailUrl==detailItem.detailUrl;});
    bool remove=found!=updated.end();
    if(remove)updated.erase(found);else{auto item=detailItem;if(!detail.posterUrl.empty())item.posterUrl=detail.posterUrl;updated.insert(updated.begin(),item);}
    if(!saveFavorites(updated)){status="收藏保存失败，请检查 SD 卡是否可写";return;}
    favorites=std::move(updated);status=remove?"已取消收藏":"已加入收藏";
};
// Save the page being left, including its selection and already loaded data.
struct NavigationPage {
    media::SearchResult detailItem;
    std::string sourceName,keyword;
    size_t activeShare;
    std::string detailSource;
    View view;
    size_t selected;
    std::string status;
    std::vector<media::SearchResult> searchItems;
    media::MediaDetail detail;
    cloud::ShareSession session;
    std::vector<cloud::CloudEntry> cloudItems;
    std::vector<std::string> dirs;
};
std::vector<NavigationPage> navigation;
auto rememberPage=[&](){
    const auto filter=sourceFilter>=0&&static_cast<size_t>(sourceFilter)<sources.size()
        ?sources[sourceFilter].name:std::string();
    navigation.push_back({detailItem,filter,activeSearchKeyword,activeShare,detailSource,view,selected,
        status,searchItems,detail,session,cloudItems,dirs});
};
auto backPage=[&](){
    if(navigation.empty())return;
    auto previous=std::move(navigation.back());navigation.pop_back();
        detailItem=std::move(previous.detailItem);detailAction=-1;summaryOpen=false;detailFieldOpen=false;playerFullscreen=false;
    // A refreshed configuration can shrink or reorder the source list while
    // a detail page is open. Never restore an index into the old list.
    sourceFilter=-1;
    if(!previous.sourceName.empty()){
        const auto found=std::find_if(sources.begin(),sources.end(),[&](const auto& source){
            return source.name==previous.sourceName;
        });
        if(found!=sources.end())sourceFilter=static_cast<int>(found-sources.begin());
    }
    activeSearchKeyword=std::move(previous.keyword);
    searchIndex.reset();
    activeShare=previous.activeShare;detailSource=std::move(previous.detailSource);
    view=previous.view;selected=previous.selected;status=std::move(previous.status);
    searchItems=std::move(previous.searchItems);detail=std::move(previous.detail);
    session=std::move(previous.session);cloudItems=std::move(previous.cloudItems);dirs=std::move(previous.dirs);
    if(view==View::Browse&&category==0){
        std::string oldTitle=selected<browseItems.size()?browseItems[selected].title:"";
        refreshHome();selected=0;
        for(size_t i=0;i<browseItems.size();++i)if(browseItems[i].title==oldTitle){selected=i;break;}
    }
};
auto runSearch=[&](const std::string& keyword){
    if(keyword.empty())return;
    if(youtubeSearchMode){
        youtubeSearchMode=false;backPage();youtubePage=YouTubePage::Explore;youtubeLoading=true;
        youtubeNavSelected=youtubeActiveNav=0;youtubeQueuedCards.clear();youtubeHomeWaitingForProxy=false;youtubePlaying=false;
        browseItems.clear();posters.clear();selected=0;youtube.search(keyword);status="YouTube · 正在搜索 "+keyword;return;
    }
    if(searchHistoryReadable){
        searchHistory.erase(std::remove(searchHistory.begin(),searchHistory.end(),keyword),searchHistory.end());
        searchHistory.insert(searchHistory.begin(),keyword);
        if(searchHistory.size()>6)searchHistory.resize(6);
        if(!saveSearchHistory(searchHistory)){searchHistoryReadable=false;status="搜索历史保存失败";}
    }
    rememberPage();activeSearchKeyword=keyword;searchIndex.reset();searchItems.clear();searchSourceStatus.clear();posters.clear();view=View::Search;selected=0;sourceFilter=-1;
    auto searchableSources=sources;
    if(!showHuangguo)searchableSources.erase(std::remove_if(searchableSources.begin(),searchableSources.end(),
        [](const auto& source){return source.api.find("HuangGuo")!=std::string::npos;}),searchableSources.end());
    searchPending=searchLoader.request(searchableSources,keyword);
    status=searchPending?"正在搜索资源...":"无法启动资源搜索";
};
auto openSearchHome=[&](){
    rememberPage();view=View::SearchHome;selected=0;
    youtubeSearchMode=categories[category].kind==9;
    status=youtubeSearchMode?"YouTube · 输入视频名称":"应用内键盘搜索";
    searchInput.clear();lastSuggestionQuery.clear();suggestionDue=0;suggestionLoading=false;
    keyboardRow=keyboardCol=0;suggestionFocus=false;suggestionSelected=0;
    suggestionLoader.cancel();searchSuggestions.clear();
    if(youtubeSearchMode)return;
    for(const auto& title:searchHistory)
        if(std::find(searchSuggestions.begin(),searchSuggestions.end(),title)==searchSuggestions.end())searchSuggestions.push_back(title);
    for(const auto& title:hotSearches)
        if(searchSuggestions.size()<10&&std::find(searchSuggestions.begin(),searchSuggestions.end(),title)==searchSuggestions.end())searchSuggestions.push_back(title);
    if(!hotSearchLoading){
        hotSearchLoader.request("okswitch:360-hot");hotSearchLoading=true;
        if(hotSearches.empty())status="正在加载热搜...";
    }
};
std::string pendingLoginFileId, pendingLoginShareId;
CloudKind pendingLoginCloud=CloudKind::Quark;
auto rememberLoginPlayback=[&](){
    pendingLoginFileId=cloudItems[selected].id;
    pendingLoginShareId=session.shareId;
    pendingLoginCloud=activeCloud;
};
auto startCloudLogin=[&](bool force=false){
    if(activeCloud==CloudKind::Baidu){
        const auto current=baiduLogin.snapshot();
        if(force){
            baiduLogin.invalidate();baidu.setSession({});baiduLoginApplied=false;
            status="已清除旧的百度登录状态，正在生成新二维码...";
        }
        baiduLogin.start();
    }else quarkLogin.start();
};
auto cleanupPlayback=[&](std::string& error){if(playbackCloud==CloudKind::Guazi){error.clear();return true;}return playbackCloud==CloudKind::Baidu?baidu.cleanupPlaybackSource(playbackSource,error):quark.cleanupPlaybackSource(playbackSource,error);};
auto openShare=[&](const std::string&raw,bool savePage=true){
    const std::string url=cleanUrl(raw);cloud::ProviderResult<cloud::ShareSession> q;
    const CloudKind requestedCloud=baidu.canHandle({url,""})?CloudKind::Baidu:CloudKind::Quark;
    if(requestedCloud==CloudKind::Baidu)baidu.resetBrowseCancel();else quark.resetBrowseCancel();
    if(requestedCloud==CloudKind::Baidu)q=baidu.resolveShare({url,""});else q=quark.resolveShare({url,""});
    if(!q.succeeded){status=q.error.message;return;}
    auto l=requestedCloud==CloudKind::Baidu?baidu.listFiles(q.value,q.value.rootId):quark.listFiles(q.value,q.value.rootId);
    if(!l.succeeded){status=l.error.message;return;}if(savePage)rememberPage();activeCloud=requestedCloud;session=std::move(q.value);cloudItems=std::move(l.value);sortCloudEntries(cloudItems);dirs={session.rootId};selected=0;view=View::Files;status="Loaded "+std::to_string(cloudItems.size())+(activeCloud==CloudKind::Baidu?" Baidu items":" Quark items");
};
auto openDetailLine=[&](size_t index)->bool{
    autoOpenFirstShare=false;
    if(index>=detail.shares.size())return false;
    // Keep the highlighted tab aligned with the line that is actually being
    // opened. Automatic fallback can cross from Quark to Baidu.
    activeShare=index;
    // A line switch from the file browser must stop exposing files belonging
    // to the previous provider while the new line is loading or logging in.
    if(view==View::Files){view=View::Shares;selected=index;cloudItems.clear();dirs.clear();session={};}
    const bool yueyueLine=detail.shares[index].url=="okswitch:yueyue";
    const bool dramaLine=detail.shares[index].url=="okswitch:huangguo";
    if(detail.shares[index].url=="okswitch:guazi"||yueyueLine||dramaLine){
        activeCloud=CloudKind::Guazi;pendingLoginLine=SIZE_MAX;autoTryingLines=false;
        cloudItems.clear();dirs.clear();session={};
        for(size_t episodeIndex=0;episodeIndex<detail.episodes.size();++episodeIndex){cloud::CloudEntry entry;entry.id=(dramaLine?"huangguo-":yueyueLine?"yueyue-":"guazi-")+std::to_string(episodeIndex);entry.name=detail.episodes[episodeIndex].label;entry.playbackHint=(dramaLine?"huangguo:":yueyueLine?"yueyue:":"")+detail.episodes[episodeIndex].opaque;entry.type=cloud::EntryType::File;cloudItems.push_back(std::move(entry));}sortCloudEntries(cloudItems);
        selected=0;view=View::Files;status=(dramaLine?"短剧剧集已加载 · ":"秒播线路已加载 · ")+std::to_string(cloudItems.size())+" 集";return true;
    }
    if(baidu.canHandle({cleanUrl(detail.shares[index].url),""})&&!baiduLoginApplied){
        activeCloud=CloudKind::Baidu;autoTryingLines=false;playerFullscreen=true;
        pendingLoginLine=index;
        startCloudLogin();status="请先扫码登录百度网盘，成功后将自动加载线路";return false;
    }
    pendingLoginLine=SIZE_MAX;
    loadingShareIndex=index;
    status="正在加载线路 "+std::to_string(index+1)+" / "+std::to_string(detail.shares.size())+"...";
    lineLoading=cloudLineLoader.request(detail.shares[index].url,index);
    if(!lineLoading)status="上一条线路仍在结束，请稍后重试";
    return lineLoading;
};
auto resumeEpisodeIndex=[&](const media::PlaybackRecord& record)->std::optional<size_t>{
    const bool sameLine=activeShare<detail.shares.size()&&cleanUrl(detail.shares[activeShare].url)==cleanUrl(record.shareUrl);
    size_t ordinal=0;
    for(size_t i=0;i<cloudItems.size();++i){
        if(cloudItems[i].type!=cloud::EntryType::File)continue;
        ++ordinal;
        if(sameLine&&(!record.fileId.empty()&&cloudItems[i].id==record.fileId))return i;
        if(!record.fileName.empty()&&cloudItems[i].name==record.fileName)return i;
    }
    int number=record.episodeNumber>0?record.episodeNumber:episodeNumberFromName(record.fileName);
    if(number>0){
        bool hasNumberedFiles=false;
        for(size_t i=0;i<cloudItems.size();++i)if(cloudItems[i].type==cloud::EntryType::File){const int candidate=episodeNumberFromName(cloudItems[i].name);if(candidate==number)return i;if(candidate>0)hasNumberedFiles=true;}
        if(hasNumberedFiles)return std::nullopt;
    }
    if(record.episodeOrdinal>0){
        ordinal=0;for(size_t i=0;i<cloudItems.size();++i)if(cloudItems[i].type==cloud::EntryType::File&&++ordinal==(size_t)record.episodeOrdinal)return i;
    }
    return std::nullopt;
};
auto continueHistoryResume=[&](){
    if(!pendingHistoryResume)return;
    while(historyLinesTried<detail.shares.size()){
        const size_t line=(historyLineStart+historyLinesTried++)%detail.shares.size();
        openDetailLine(line);
        if(view==View::Files){
            if(auto index=resumeEpisodeIndex(*pendingHistoryResume)){selected=*index;status="已定位上次观看的 "+cloudItems[selected].name+" · 按 A 继续";return;}
            continue;
        }
        if(lineLoading||pendingLoginLine<detail.shares.size())return;
    }
    status="当前来源没有找到上次观看的集数，请选择其他来源";
    if(detailItem.detailUrl==pendingHistoryResume->item.detailUrl){
        const std::string title=pendingHistoryResume->item.title;
        runSearch(title);
        status="原来源不可用，已搜索同剧其他来源 · 选中后继续播放";
    }
};
auto openResource=[&](const media::SearchResult& item){
    if(resourceLoading)return;
    if(item.detailUrl.rfind("okswitch:huangguo:",0)==0)pendingHistoryResume.reset();
    else if(!pendingHistoryResume||searchKey(pendingHistoryResume->item.title)!=searchKey(item.title)){
        if(const auto* prior=playbackHistory.findSeriesByTitle(item.title))pendingHistoryResume=*prior;
        else pendingHistoryResume.reset();
    }
    if(searchPending){
        status="正在停止后台搜索...";
        searchLoader.cancel();
        searchPending=false;
    }
    if(!detailLoader.request(item)){status="无法启动详情加载";return;}
    resourceLoading=true;status="正在后台加载详情...";
};
auto drawLogin=[&](SDL_Rect area,bool full){
    SDL_SetRenderDrawColor(r,8,13,22,255);SDL_RenderFillRect(r,&area);
    const auto& modules=activeCloud==CloudKind::Baidu?baiduLoginView.modules:loginView.modules;
    const int qrSize=activeCloud==CloudKind::Baidu?baiduLoginView.size:loginView.size;
    const std::string message=activeCloud==CloudKind::Baidu?baiduLoginView.message:loginView.message;
    if(!modules.empty()&&qrSize>0){
        int cell=std::max(1,std::min(area.w-30,area.h-(full?100:46))/(qrSize+8));
        int pixels=cell*(qrSize+8);
        int x=area.x+(area.w-pixels)/2,y=area.y+8;
        SDL_SetRenderDrawColor(r,255,255,255,255);SDL_Rect paper{x,y,pixels,pixels};SDL_RenderFillRect(r,&paper);
        SDL_SetRenderDrawColor(r,0,0,0,255);
        for(int row=0;row<qrSize;++row)for(int col=0;col<qrSize;++col)if(modules[row*qrSize+col]){
            SDL_Rect module{x+(col+4)*cell,y+(row+4)*cell,cell,cell};SDL_RenderFillRect(r,&module);
        }
    }
    uiText.draw(message,area.x+10,area.y+area.h-35,area.w-20,true);
    if(full)uiText.draw("B 返回小窗 · 二维码超时后按 A 重试",area.x+10,area.y+area.h-10,area.w-20,true);
    if(!full&&detailAction==2){SDL_SetRenderDrawColor(r,55,200,160,255);SDL_RenderDrawRect(r,&area);}
};
const std::string apiKey="0ac44ae016490db2204ce0a042db2916";
auto requestYoutubeHome=[&](){
    youtubeActiveNav=1;youtubeRefreshPending=false;
    youtubePage=YouTubePage::Explore;
    // A saved subscription is started in the background. Do not send the first
    // YouTube request directly while its local proxy is still coming up.
    // Without a subscription, direct access starts immediately.
    if(subscriptionBoot.thread&&!subscriptionBoot.done.load()){
        youtubeHomeWaitingForProxy=true;
        youtubeLoading=true;
        status="YouTube · 正在连接已选代理节点 · B 取消";
        return;
    }
    youtubeHomeWaitingForProxy=false;
    youtube.home();
    youtubeLoading=true;
    status=subscriptionBoot.error.empty()?"YouTube · 正在加载首页...":
        "YouTube · 订阅节点未连接，正在尝试直连...";
};
auto loadBrowse=[&](){
    miguPlaybackLoader.cancel();miguPlaybackLoading=false;miguClipsLoader.cancel();miguClipsLoading=false;
    miguScheduleLoader.cancel();miguScheduleFocus=false;miguTeamPicker=false;
    youtube.cancel();youtubeLoading=false;youtubePlaying=false;youtubeSearchMode=false;
    youtubeHomeWaitingForProxy=false;youtubeQueuedCards.clear();
    browseItems.clear();posters.clear();selected=0;view=View::Browse;
    const int kind=categories[category].kind;
    if(kind==8||kind==9)catalogLoader.cancel();
    if(kind==9){
        youtubeNavFocus=false;youtubeNavSelected=youtubeActiveNav=1;youtubePage=YouTubePage::Explore;
        if(netReady)requestYoutubeHome();else status="YouTube · 网络尚未就绪";
    }else if(kind==8){
        footballMatches.clear();miguMatches.clear();miguClips.clear();miguLiveMatches.clear();
        footballMatchFocus=false;miguMatchFocus=false;miguClipFocus=false;miguLiveFocus=false;
        cctvChannelFocus=false;liveError.clear();footballSourceSelected=0;
        status="足球直播 · 选择线路后按 A 加载赛事";
    }else if(kind==10){
        catalogLoader.request("okswitch:huangguo:"+std::string(dramaSections[dramaSection])+":"+std::to_string(page));
        status="热播短剧 · 正在加载"+std::string(dramaSectionNames[dramaSection])+"...";
    }else{
        const int start=(page-1)*20;
        const std::string suffix="?apikey="+apiKey+"&start="+std::to_string(start)+"&count=20";
        std::string endpoint;
        switch(categories[category].kind){
            case 0:endpoint="subject_collection/subject_real_time_hotest/items"+suffix;break;
            case 1:endpoint="movie/hot_gaia?apikey="+apiKey+"&sort=recommend&area=%E5%85%A8%E9%83%A8&start="+std::to_string(start)+"&count=20";break;
            case 2:endpoint="subject_collection/tv_hot/items"+suffix;break;
            case 3:endpoint="subject_collection/show_hot/items"+suffix;break;
            case 4:endpoint="movie/recommend?apikey="+apiKey+"&sort="+sortCodes[sortIndex]+"&tags=&start="+std::to_string(start)+"&count=20";break;
            case 5:endpoint="tv/recommend?apikey="+apiKey+"&sort="+sortCodes[sortIndex]+"&tags=&start="+std::to_string(start)+"&count=20";break;
            case 6:endpoint="subject_collection/movie_real_time_hotest/items"+suffix;break;
            default:endpoint="subject_collection/tv_real_time_hotest/items"+suffix;break;
        }
        catalogLoader.request(endpoint);
        if(category==0)refreshHome();
        status="正在加载 "+std::string(categories[category].name)+"...";
    }
};
auto receiveBrowse=[&](){
    // A result that arrives behind a search or detail dialog must stay
    // pending until its list can be updated without moving the dialog cursor.
    if(view!=View::Browse)return;
    media::SearchResponse q;media::CatalogLoader::State state{};
    if(!catalogLoader.poll(q,&state)||categories[category].kind==8||categories[category].kind==9)return;
    if(!q.succeeded){
        status=q.error.empty()?"暂时无法获取目录":q.error;
        return;
    }
    if(category==0)homeRecommendations=std::move(q.items);
    const bool hadSelection=selected<browseItems.size();
    const auto keep=hadSelection?browseItems[selected].detailUrl:std::string();
    const auto title=hadSelection?browseItems[selected].title:std::string();
    if(category==0)refreshHome();else browseItems=std::move(q.items);
    if(hadSelection){
        const auto match=std::find_if(browseItems.begin(),browseItems.end(),[&](const auto& card){
            return !keep.empty()?card.detailUrl==keep:card.title==title;
        });
        if(match!=browseItems.end())selected=(size_t)(match-browseItems.begin());
    }
    if(selected>=browseItems.size())selected=browseItems.empty()?0:browseItems.size()-1;
    status=std::string(categories[category].name)+" · 共 "+std::to_string(q.total?q.total:(int)browseItems.size())+" 项";
    if(state==media::CatalogLoader::State::Refreshing)status+=" · 正在后台刷新";
    if(state==media::CatalogLoader::State::CachedAfterError)status+=" · 刷新失败，已保留上次列表";
};
padConfigureInput(1,HidNpadStyleSet_NpadStandard);PadState pad;padInitializeDefault(&pad);
auto miguSignIn=[&](){
    miguLogin.start();SDL_Texture* qrTexture=nullptr;unsigned shownQrRevision=0;bool accepted=false;
    while(appletMainLoop()){
        padUpdate(&pad);const u64 key=padGetButtonsDown(&pad);
        if(key&HidNpadButton_B){miguLogin.cancel();break;}
        auto state=miguLogin.snapshot();
        if((key&HidNpadButton_A)&&!state.running&&!state.authenticated){
            if(qrTexture){SDL_DestroyTexture(qrTexture);qrTexture=nullptr;}shownQrRevision=0;
            miguLogin.start();state=miguLogin.snapshot();
        }
        if(state.qrRevision!=shownQrRevision&&!state.qrJpeg.empty()){
            if(qrTexture)SDL_DestroyTexture(qrTexture);
            qrTexture=miguQrTexture(r,state.qrJpeg);shownQrRevision=state.qrRevision;
        }
        SDL_SetRenderDrawColor(r,8,13,22,255);SDL_RenderClear(r);
        uiText.draw("咪咕视频官方扫码登录",385,75,520,true);
        if(qrTexture){SDL_Rect box{455,130,370,370};SDL_RenderCopy(r,qrTexture,nullptr,&box);}
        uiText.draw(state.message,250,535,800,true);
        uiText.draw(state.running?"请用咪咕视频 App 扫码 · B 取消":"A 获取新二维码 · B 返回",300,590,690,true);
        SDL_RenderPresent(r);
        if(state.authenticated){migu.setSession(state.session);accepted=true;break;}
        SDL_Delay(16);
    }
    if(qrTexture)SDL_DestroyTexture(qrTexture);
    return accepted;
};
std::string sourceConfigUrl=stringSetting("sourceUrl");
if(sourceConfigUrl.rfind("https://",0)!=0&&sourceConfigUrl.rfind("http://",0)!=0)sourceConfigUrl=defaultSourceUrl;
std::string youtubeSubscriptionUrl=subscriptionBoot.url;
size_t youtubeSubscriptionIndex=subscriptionBoot.index;
std::string youtubeSubscriptionName;
auto finishSubscriptionBoot=[&](){
    if(!subscriptionBoot.thread||!subscriptionBoot.done.load())return false;
    SDL_WaitThread(subscriptionBoot.thread,nullptr);
    subscriptionBoot.thread=nullptr;
    youtubeSubscriptionName=subscriptionBoot.name;
    if(!youtubeSubscriptionName.empty()){
        youtubeSubscriptionIndex=subscriptionBoot.resolvedIndex;
        // Keep text-file imports editable. Only upgrade a URL saved in settings.
        if(stringSetting("youtubeSubscriptionUrl")==youtubeSubscriptionUrl
            &&(subscriptionBoot.index!=youtubeSubscriptionIndex||subscriptionBoot.savedName!=youtubeSubscriptionName))
            saveYoutubeSubscription(youtubeSubscriptionUrl,youtubeSubscriptionIndex,youtubeSubscriptionName);
    }
    return true;
};
bool autoPlayNext=!json_is_false(settings.get("autoPlayNext"));
Uint32 lastEpisodeNoticeUntil=0;
auto settingsCloudLogin=[&](bool isBaidu){
    if(isBaidu)baiduLogin.start();else quarkLogin.start();
    while(appletMainLoop()){
        padUpdate(&pad);const u64 key=padGetButtonsDown(&pad);
        if(key&HidNpadButton_B){if(isBaidu)baiduLogin.cancel();else quarkLogin.cancel();break;}
        auto q=quarkLogin.snapshot();auto b=baiduLogin.snapshot();
        bool running=isBaidu?b.running:q.running,authenticated=isBaidu?b.authenticated:q.authenticated;
        if(authenticated){if(isBaidu){baidu.setSession(b.session);baiduLoginApplied=true;}else{quark.setSession(q.session);loginApplied=true;}break;}
        if((key&HidNpadButton_A)&&!running){if(isBaidu)baiduLogin.start();else quarkLogin.start();}
        const auto& modules=isBaidu?b.modules:q.modules;const int size=isBaidu?b.size:q.size;
        SDL_SetRenderDrawColor(r,18,24,38,255);SDL_RenderClear(r);
        uiText.draw(isBaidu?"百度网盘登录":"夸克网盘登录",440,65,450,true);
        if(size>0&&modules.size()>=(size_t)size*size){
            const int cell=std::max(1,380/(size+8)),pixels=cell*(size+8),x=(1280-pixels)/2,y=135;
            SDL_SetRenderDrawColor(r,255,255,255,255);SDL_Rect paper{x,y,pixels,pixels};SDL_RenderFillRect(r,&paper);
            SDL_SetRenderDrawColor(r,0,0,0,255);
            for(int row=0;row<size;++row)for(int col=0;col<size;++col)if(modules[row*size+col]){SDL_Rect dot{x+(col+4)*cell,y+(row+4)*cell,cell,cell};SDL_RenderFillRect(r,&dot);}
        }
        uiText.draw(isBaidu?b.message:q.message,180,545,920,true);
        uiText.draw("请用对应网盘 App 扫码 · A 重试 · B 返回",280,610,850,true);
        SDL_RenderPresent(r);SDL_Delay(16);
    }
};
auto settingsYouTubeLogin=[&](bool tvProbe=false){
    if(!youtube.configured())return std::string("请将 youtube-cookie.txt 放到 SD 卡 /switch/OKSwitch/，或配置 youtube-oauth.json");
    if(youtubeLoading)youtubeRefreshPending=true;
    if(tvProbe)youtube.beginTvLoginProbe();else youtube.beginLogin();std::string message,qrUrl,outcome;
    uint8_t loginQr[qrcodegen_BUFFER_LEN_MAX]{},loginTemp[qrcodegen_BUFFER_LEN_MAX]{};bool loginQrReady=false;
    while(appletMainLoop()){
        padUpdate(&pad);const u64 key=padGetButtonsDown(&pad);
        if(key&HidNpadButton_B){if(!outcome.empty())return outcome;youtube.cancel();return std::string("已取消 YouTube 配对");}
        if(!outcome.empty()){
            if(key&HidNpadButton_A){outcome.clear();qrUrl.clear();youtube.beginTvLoginProbe();continue;}
            SDL_SetRenderDrawColor(r,18,24,38,255);SDL_RenderClear(r);
            uiText.draw("YouTube 电视端实验结果",375,95,650,true);
            const auto details=outcome.find(" · ");
            uiText.draw(outcome.substr(0,details),130,220,1050,true);
            if(details!=std::string::npos){
                const auto extra=outcome.substr(details+3);const auto split=extra.find("; ");
                uiText.draw(extra.substr(0,split),130,315,1050,true);
                if(split!=std::string::npos)uiText.draw(extra.substr(split+2),130,395,1050,true);
            }
            uiText.draw("A 重新测试 · B 返回设置",410,605,600,true);
            SDL_RenderPresent(r);SDL_Delay(16);continue;
        }
        media::YouTubeResult result;if(youtube.poll(result)){
            outcome=result.succeeded?result.message:result.error;
            if(!tvProbe)return outcome;
            continue;
        }
        const auto state=youtube.loginState();
        if((key&HidNpadButton_A)&&!state.running){if(tvProbe)youtube.beginTvLoginProbe();else youtube.beginLogin();}
        SDL_SetRenderDrawColor(r,18,24,38,255);SDL_RenderClear(r);
        uiText.draw(tvProbe?"YouTube 电视端配对实验":"YouTube 账号登录",445,75,550,true);
        if(!state.verificationUrl.empty()){
            if(qrUrl!=state.verificationUrl){qrUrl=state.verificationUrl;loginQrReady=qrcodegen_encodeText(qrUrl.c_str(),loginTemp,loginQr,qrcodegen_Ecc_LOW,qrcodegen_VERSION_MIN,qrcodegen_VERSION_MAX,qrcodegen_Mask_AUTO,true);}
            if(loginQrReady){
                const int size=qrcodegen_getSize(loginQr),cell=300/(size+8),pixels=cell*(size+8);
                SDL_SetRenderDrawColor(r,255,255,255,255);SDL_Rect paper{190,170,pixels,pixels};SDL_RenderFillRect(r,&paper);
                SDL_SetRenderDrawColor(r,0,0,0,255);
                for(int row=0;row<size;++row)for(int col=0;col<size;++col)if(qrcodegen_getModule(loginQr,col,row)){SDL_Rect dot{190+(col+4)*cell,170+(row+4)*cell,cell,cell};SDL_RenderFillRect(r,&dot);}
            }
            uiText.draw("手机扫码打开授权页",550,185,600,true);
            uiText.draw(state.verificationUrl,550,245,640,true);
            uiText.draw("输入配对码",550,325,400,true);
            uiText.draw(state.userCode,550,385,640,true);
        }
        uiText.draw(state.message,160,535,960,true);
        uiText.draw("A 重新申请 · B 返回",465,630,500,true);
        SDL_RenderPresent(r);SDL_Delay(16);
    }
    youtube.cancel();return std::string("已取消 YouTube 配对");
};
auto settingsLanSubscription=[&](std::string& url,net::LanTextInput::Mode mode=net::LanTextInput::Mode::Subscription)->std::string{
    if(!netReady)return "网络尚未就绪";
    net::LanTextInput input(mode);std::string error;
    if(!input.start(error))return error;
    uint8_t temporary[qrcodegen_BUFFER_LEN_MAX]{},qr[qrcodegen_BUFFER_LEN_MAX]{};
    const bool encoded=qrcodegen_encodeText(input.url().c_str(),temporary,qr,qrcodegen_Ecc_LOW,
        qrcodegen_VERSION_MIN,qrcodegen_VERSION_MAX,qrcodegen_Mask_AUTO,true);
    if(!encoded){input.stop();return "无法生成局域网二维码";}
    const int size=qrcodegen_getSize(qr);
    while(appletMainLoop()&&!input.completed()){
        padUpdate(&pad);if(padGetButtonsDown(&pad)&HidNpadButton_B){input.stop();return "已取消手机输入";}
        SDL_SetRenderDrawColor(r,18,24,38,255);SDL_RenderClear(r);
        uiText.draw(mode==net::LanTextInput::Mode::OAuthConfig?"YouTube 客户端 · 手机扫码导入":
            mode==net::LanTextInput::Mode::SourceConfig?"视频源配置 · 手机扫码输入":"机场订阅 · 手机扫码输入",365,48,700,true);
        const int cell=std::max(1,390/(size+8)),pixels=cell*(size+8),x=(1280-pixels)/2,y=122;
        SDL_SetRenderDrawColor(r,255,255,255,255);SDL_Rect paper{x,y,pixels,pixels};SDL_RenderFillRect(r,&paper);
        SDL_SetRenderDrawColor(r,0,0,0,255);
        for(int row=0;row<size;++row)for(int col=0;col<size;++col)
            if(qrcodegen_getModule(qr,col,row)){SDL_Rect dot{x+(col+4)*cell,y+(row+4)*cell,cell,cell};SDL_RenderFillRect(r,&dot);}
        uiText.draw(input.url(),(1280-uiText.width(input.url()))/2,535,1120,true);
        uiText.draw(mode==net::LanTextInput::Mode::OAuthConfig?"同一局域网 · 粘贴 Google 客户端 JSON · B 取消":"手机和 Switch 连接同一局域网 · 粘贴链接后发送 · B 取消",180,605,1000,true);
        SDL_RenderPresent(r);SDL_Delay(16);
    }
    const bool received=input.completed();
    if(received)url=input.value();
    input.stop();
    return received?"":"已取消手机输入";
};
auto importYoutubeOAuth=[&]()->std::string{
    std::string raw;const std::string cancelled=settingsLanSubscription(raw,net::LanTextInput::Mode::OAuthConfig);
    if(!cancelled.empty())return cancelled;
    json_error_t parseError{};json_t* root=json_loadb(raw.data(),raw.size(),0,&parseError);
    if(!root)return "客户端 JSON 格式错误";
    json_t* values=json_object_get(root,"installed");if(!json_is_object(values))values=root;
    auto* idValue=json_object_get(values,"client_id");auto* secretValue=json_object_get(values,"client_secret");
    const std::string id=json_is_string(idValue)?json_string_value(idValue):"";
    const std::string secret=json_is_string(secretValue)?json_string_value(secretValue):"";
    json_decref(root);
    if(id.size()>250||id.size()<30||id.find(".apps.googleusercontent.com")==std::string::npos||secret.empty()||secret.size()>300||
       id.find_first_of(" \r\n\t")!=std::string::npos||secret.find_first_of(" \r\n\t")!=std::string::npos)return "不是有效的 Google 电视客户端 JSON";
    if(mkdir("sdmc:/switch",0777)!=0&&errno!=EEXIST)return "无法建立 SD 卡目录";
    if(mkdir("sdmc:/switch/OKSwitch",0777)!=0&&errno!=EEXIST)return "无法建立 SD 卡目录";
    const char* path="sdmc:/switch/OKSwitch/youtube-oauth.json";
    const std::string temporary=std::string(path)+".tmp";
    json_t* saved=json_pack("{s:s,s:s}","client_id",id.c_str(),"client_secret",secret.c_str());
    const bool written=saved&&json_dump_file(saved,temporary.c_str(),JSON_INDENT(2))==0;
    if(saved)json_decref(saved);
    if(!written)return "客户端配置保存失败";
    const std::string backup=std::string(path)+".bak";std::remove(backup.c_str());
    if(std::rename(path,backup.c_str())!=0&&errno!=ENOENT)return "无法备份原客户端配置";
    if(std::rename(temporary.c_str(),path)!=0){std::rename(backup.c_str(),path);return "客户端配置保存失败";}
    std::remove(backup.c_str());youtube.reloadConfig();
    return "YouTube 客户端已导入；按 A 申请配对码";
};
auto settingsSubscription=[&](bool fromLan)->std::string{
    if(subscriptionBoot.thread&&!finishSubscriptionBoot())return "订阅正在后台连接，请稍后再试";
    std::string url=youtubeSubscriptionUrl;
    if(fromLan){
        const std::string error=settingsLanSubscription(url);
        if(!error.empty())return error;
    }else if(url.empty()&&!keyboard(url,"Proxy subscription","Paste HTTPS subscription URL"))return "已取消订阅设置";
    if(url.empty()){
        if(!saveYoutubeSubscription("",0))return "清除订阅失败，请检查 SD 卡";
        youtubeSubscriptionUrl.clear();youtubeSubscriptionName.clear();youtubeTunnel->stop();subscriptionBoot.error.clear();youtube.setProxy(youtubeProxyUrl);
        return "已清除订阅代理";
    }
    if(url.rfind("https://",0)!=0||url.find_first_of(" \r\n\t")!=std::string::npos)return "订阅地址必须是完整的 HTTPS 链接";
    if(!netReady)return "网络尚未就绪";
    SubscriptionFetch fetch;fetch.http=&http;fetch.url=url;
    SDL_Thread* thread=SDL_CreateThread(subscriptionFetchEntry,"subscription-fetch",&fetch);
    if(!thread)return "无法启动订阅下载";
    bool cancelled=false;
    while(appletMainLoop()&&!fetch.done.load()){
        padUpdate(&pad);if(padGetButtonsDown(&pad)&HidNpadButton_B){fetch.cancel.store(true);cancelled=true;break;}
        SDL_SetRenderDrawColor(r,18,24,38,255);SDL_RenderClear(r);
        uiText.draw("正在读取代理订阅...",420,270,500,true);
        uiText.draw("B 取消",565,360,220,true);
        SDL_RenderPresent(r);SDL_Delay(16);
    }
    if(!fetch.done.load())fetch.cancel.store(true);
    SDL_WaitThread(thread,nullptr);
    if(cancelled)return "已取消订阅下载";
    if(!fetch.error.empty())return fetch.error;
    if(fetch.nodes.empty())return "订阅里没有可用节点";
    const auto activeNode=url==youtubeSubscriptionUrl&&!youtubeSubscriptionName.empty()
        ?net::savedNodeIndex(fetch.nodes,youtubeSubscriptionIndex,youtubeSubscriptionName):std::nullopt;
    net::NodeLatency latency(fetch.nodes);
    size_t selected=0; // First row selects a measured, reachable node automatically.
    int previousDirection=0;Uint32 directionRepeatAt=0;
    while(appletMainLoop()){
        padUpdate(&pad);u64 key=padGetButtonsDown(&pad);
        const auto stick=padGetStickPos(&pad,0);
        const int direction=stick.y>16000?-1:stick.y<-16000?1:0;
        const Uint32 directionNow=SDL_GetTicks();
        if(direction&&(direction!=previousDirection||SDL_TICKS_PASSED(directionNow,directionRepeatAt))){
            key|=direction<0?HidNpadButton_Up:HidNpadButton_Down;
            directionRepeatAt=directionNow+(direction!=previousDirection?320:95);
        }
        previousDirection=direction;
        if(key&HidNpadButton_B)return "已取消节点选择";
        if(key&HidNpadButton_Up)selected=selected?selected-1:fetch.nodes.size();
        if(key&HidNpadButton_Down)selected=selected<fetch.nodes.size()?selected+1:0;
        if(key&HidNpadButton_A){
            const bool automatic=selected==0;
            std::vector<size_t> candidates;
            if(automatic){
                const Uint64 started=SDL_GetTicks64();
                for(;;){
                    if(!appletMainLoop())return "已取消自动选择";
                    padUpdate(&pad);
                    if(padGetButtonsDown(&pad)&HidNpadButton_B)return "已取消自动选择";
                    const auto measured=latency.snapshot();
                    const auto successes=std::count_if(measured.begin(),measured.end(),[](int ms){return ms>0;});
                    const auto pending=std::count_if(measured.begin(),measured.end(),[](int ms){return ms==-1||ms==-2;});
                    if(!pending||successes>=8||SDL_GetTicks64()-started>=4200){
                        candidates=net::nodeCandidates(fetch.nodes,measured);break;
                    }
                    SDL_SetRenderDrawColor(r,18,24,38,255);SDL_RenderClear(r);
                    uiText.draw("正在检测连接延迟 · 已测 "+std::to_string(measured.size()-pending)
                        +" 个 · B 取消",265,320,910,true);
                    SDL_RenderPresent(r);SDL_Delay(35);
                }
            }else candidates.push_back(selected-1);
            latency.finish();
            if(candidates.empty())return "尚无可连接节点，请稍后重试或手动选择";
            net::NodeSelection test(http,fetch.nodes,std::move(candidates),automatic);
            auto* worker=SDL_CreateThread(net::NodeSelection::run,"node-selection",&test);
            if(!worker)return "无法启动节点测试";
            while(!test.done.load()){
                padUpdate(&pad);
                if(!appletMainLoop()||(padGetButtonsDown(&pad)&HidNpadButton_B))test.cancel.store(true);
                const size_t step=test.step.load(),trial=step/2;
                const auto& node=fetch.nodes[test.candidates[trial]];
                SDL_SetRenderDrawColor(r,18,24,38,255);SDL_RenderClear(r);
                uiText.draw(std::to_string(trial+1)+" / "+std::to_string(test.candidates.size())
                     +"    "+node.name,150,268,980,true);
                const char* phase=step%2?"测试 YouTube 下载速度（128 KiB）":"验证 YouTube 连通性";
                uiText.draw(test.cancel.load()?"正在取消，保留之前的线路":std::string(phase)+" · B 取消",150,334,980,true);
                SDL_RenderPresent(r);SDL_Delay(25);
            }
            SDL_WaitThread(worker,nullptr);
            if(test.cancel.load())return "已取消，保留之前的线路";
            if(!test.winner)return (automatic?"自动选择失败 · ":"节点不可用 · ")+test.error;
            if(!saveYoutubeSubscription(url,test.selected,fetch.nodes[test.selected].name))return "订阅保存失败，保留之前的线路";
            youtubeSubscriptionUrl=url;youtubeSubscriptionIndex=test.selected;
            youtubeSubscriptionName=fetch.nodes[test.selected].name;
            youtubeTunnel.swap(test.winner);
            subscriptionBoot.proxy=youtubeTunnel.get();subscriptionBoot.error.clear();
            youtube.setProxy(youtubeTunnel->proxyUrl());
            if(!automatic)return "已选择代理节点 · "+youtubeSubscriptionName;
            return "已自动选择 · "+youtubeSubscriptionName+(test.sampleMs
                ?" · 128 KiB 用时 "+std::to_string(test.sampleMs)+" ms":" · 按连通延迟选择（下载样本不足）");
        }
        SDL_SetRenderDrawColor(r,18,24,38,255);SDL_RenderClear(r);
        uiText.draw("YouTube 订阅节点 · "+std::to_string(fetch.nodes.size())+" 个",60,35,1000,true);
        uiText.draw("上下选择 · A 使用 · B 返回",60,650,1100,true);
        const size_t first=(selected/9)*9;
        latency.focus(first?first-1:0);
        const auto delays=latency.snapshot();
        uiText.draw("自动选择会比较最多 3 个节点的连通性和下载速度，优先校验证书的节点",60,610,1100,true);
        for(size_t i=first;i<std::min(first+9,fetch.nodes.size()+1);++i){
            SDL_Rect box{60,88+(int)(i-first)*60,1160,52};
            SDL_SetRenderDrawColor(r,i==selected?55:28,i==selected?150:46,i==selected?125:68,255);SDL_RenderFillRect(r,&box);
            if(i==0){uiText.draw("自动选择",78,box.y+13,700,true);uiText.draw("优先可信节点",800,box.y+13,185,true);continue;}
            const size_t index=i-1;
            uiText.draw((activeNode==index?"使用中 · ":"")+fetch.nodes[index].name,78,box.y+13,700,true);
            uiText.draw(fetch.nodes[index].allowInsecure?"不校验证书":"校验证书",800,box.y+13,185,true);
            const int delay=delays[index];
            const std::string label=delay>=0?std::to_string(delay)+" ms":delay==-1?"待检测":delay==-2?"检测中":delay==-3?"超时":"连接失败";
            uiText.draw(label,1020,box.y+13,180,true);
        }
        SDL_RenderPresent(r);SDL_Delay(16);
    }
    return "已取消节点选择";
};
bool exitForUpdate=false;
auto openSettings=[&](){
    const auto previousRevision=youtube.settingsRevision();
    const auto previousIndex=youtubeSubscriptionIndex;
    const auto previousSubscription=youtubeSubscriptionUrl;
    int row=0;bool confirmLogout=false;std::string message="选择账号登录，或调整播放与视频源设置";
    if(!settings.readable())message="设置文件无法读取，原文件已保留，本次禁止覆盖";
    else if(settings.recovered())message="已从备份恢复设置";
    else if(!subscriptionBoot.thread&&!subscriptionBoot.error.empty())message="订阅连接失败："+subscriptionBoot.error;
    if(FILE* file=std::fopen("sdmc:/switch/OKSwitch/update-error.txt","rb")){
        char buffer[256]{};const size_t count=std::fread(buffer,1,sizeof(buffer)-1,file);
        std::fclose(file);std::remove("sdmc:/switch/OKSwitch/update-error.txt");
        if(count)message="上次安装失败："+std::string(buffer,count);
    }
    const char* names[]={"夸克网盘","百度网盘","咪咕视频","YouTube 账号","自动播放下集","YouTube 网络代理","YouTube 机场订阅","视频源配置地址","重新加载视频源","清除视频源地址","显示黄果短剧","在线更新"};
    bool quarkSaved=false,baiduSaved=false,miguSaved=false,youtubeConfigured=false;
    auto refreshAccountFlags=[&](){
        quarkSaved=loginApplied||hasSavedLogin("sdmc:/switch/OKSwitch/quark-session.json");
        baiduSaved=baiduLoginApplied||hasSavedLogin("sdmc:/switch/OKSwitch/baidu-session-v2.json");
        miguSaved=miguLogin.savedSession().valid();
        youtubeConfigured=youtube.configured();
    };
    refreshAccountFlags();
    int settingsStickDirection=0;Uint32 settingsStickRepeatAt=0;
    Uint32 settingsButtonRepeatAt=0;int settingsButtonDirection=0;
    while(appletMainLoop()){
        padUpdate(&pad);
        if(!(padGetButtons(&pad)&HidNpadButton_Minus))break;
        SDL_Delay(8);
    }
    while(appletMainLoop()){
        if(finishSubscriptionBoot()&&!subscriptionBoot.error.empty())
            message="订阅连接失败："+subscriptionBoot.error;
        padUpdate(&pad);u64 key=padGetButtonsDown(&pad);
        const auto stick=padGetStickPos(&pad,0);
        const int direction=stick.y>16000?-1:stick.y<-16000?1:0;
        const int buttonDirection=(padGetButtons(&pad)&HidNpadButton_Up)?-1:
            (padGetButtons(&pad)&HidNpadButton_Down)?1:0;
        const Uint32 now=SDL_GetTicks();
        if(buttonDirection&&(buttonDirection!=settingsButtonDirection||SDL_TICKS_PASSED(now,settingsButtonRepeatAt))){
            key|=buttonDirection<0?HidNpadButton_Up:HidNpadButton_Down;
            settingsButtonRepeatAt=now+(buttonDirection!=settingsButtonDirection?320:95);
        }
        settingsButtonDirection=buttonDirection;
        if(direction&&(direction!=settingsStickDirection||SDL_TICKS_PASSED(now,settingsStickRepeatAt))){
            key|=direction<0?HidNpadButton_Up:HidNpadButton_Down;
            settingsStickRepeatAt=now+(direction!=settingsStickDirection?320:95);
        }
        settingsStickDirection=direction;
        bool accountAction=confirmLogout&&(key&HidNpadButton_A);
        if(confirmLogout){
            if(key&HidNpadButton_B)confirmLogout=false;
            else if(key&HidNpadButton_A){
                bool ok=false;
                if(row==0){ok=quarkLogin.logout();quark.setSession({});loginApplied=false;loginView={};}
                else if(row==1){ok=baiduLogin.logout();baidu.setSession({});baiduLoginApplied=false;baiduLoginView={};}
                else if(row==2){ok=miguLogin.logout();migu.setSession({});}
                else ok=youtube.signOut();
                pendingLoginFileId.clear();pendingLoginLine=SIZE_MAX;autoOpenFirstShare=false;autoTryingLines=false;
                message=ok?std::string(names[row])+" · 已退出登录":"本次登录已清除，但 SD 卡上的登录文件删除失败";
                confirmLogout=false;
            }
            key=0;
        }else{
            if(key&(HidNpadButton_B|HidNpadButton_Minus))break;
            if(key&HidNpadButton_Up)row=row?row-1:11;
            if(key&HidNpadButton_Down)row=row<11?row+1:0;
            accountAction=row<4&&(key&(HidNpadButton_A|HidNpadButton_Plus|HidNpadButton_Y));
            if((key&HidNpadButton_X)&&row<4)confirmLogout=true;
            else if((key&HidNpadButton_X)&&row==6){
                if(subscriptionBoot.thread&&!subscriptionBoot.done.load())message="订阅仍在连接，请稍后清除";
                else if(!saveYoutubeSubscription("",0))message="清除订阅失败，请检查 SD 卡";
                else{youtubeSubscriptionUrl.clear();youtubeSubscriptionName.clear();youtubeTunnel->stop();subscriptionBoot.error.clear();youtube.setProxy(youtubeProxyUrl);message="已清除机场订阅";}
            }
            else if((key&HidNpadButton_Y)&&row==3){message=importYoutubeOAuth();
            }
            else if((key&HidNpadButton_Y)&&row==6){message=settingsSubscription(true);
            }
            else if((key&HidNpadButton_Y)&&row==7){
                std::string candidate;message=settingsLanSubscription(candidate,net::LanTextInput::Mode::SourceConfig);
                if(message.empty()){
                    if(!saveSourceUrl(candidate))message="地址保存失败，请检查 SD 卡";
                    else{sourceConfigUrl=candidate;sourceConfigLoader.request(candidate);status="正在加载视频源配置...";break;}
                }
            }
            else if((key&HidNpadButton_Plus)&&row==3){message=settingsYouTubeLogin(true);
            }
            else if(key&HidNpadButton_A){
                if(row<4){
                    if(!netReady)message="网络尚未就绪";
                    else if(row==2)message=miguSignIn()?"咪咕登录成功":"咪咕登录未完成";
                    else if(row==3)message=settingsYouTubeLogin();
                    else{settingsCloudLogin(row==1);message="账号状态已更新";}
                }else if(row==4){
                    const bool next=!autoPlayNext;
                    if(settings.set("autoPlayNext",json_boolean(next))){autoPlayNext=next;message=next?"已开启自动播放下集":"已关闭自动播放下集";}
                    else message="设置保存失败，请检查 SD 卡";
                }else if(row==5){
                    if(subscriptionBoot.thread&&!subscriptionBoot.done.load())message="订阅仍在连接，请稍后切换代理";
                    else{
                    std::string proxy=youtubeProxyUrl;
                    if(keyboard(proxy,"YouTube proxy","Enter http://host:port or leave empty")){
                        const bool valid=proxy.empty()||proxy.rfind("http://",0)==0||proxy.rfind("socks5://",0)==0||proxy.rfind("socks5h://",0)==0;
                        if(!valid||proxy.find_first_of(" \r\n\t")!=std::string::npos)message="代理格式应为 http://地址:端口 或 socks5h://地址:端口";
                        else if(!settings.update(json_pack("{s:s,s:s,s:i,s:s}","youtubeProxy",proxy.c_str(),
                            "youtubeSubscriptionUrl","","youtubeSubscriptionIndex",0,"youtubeSubscriptionName","")))message="代理保存失败，请检查 SD 卡";
                        else{youtubeProxyUrl=proxy;youtubeSubscriptionUrl.clear();youtubeSubscriptionName.clear();youtubeTunnel->stop();subscriptionBoot.error.clear();youtube.setProxy(proxy);message=proxy.empty()?"YouTube 已切换为直连":"YouTube 代理已更新";}
                    }
                    }
                }else if(row==6){message=settingsSubscription(false);
                }else if(row==10){
                    const bool next=!showHuangguo;
                    if(!settings.set("showHuangguo",json_boolean(next)))message="设置保存失败，请检查 SD 卡";
                    else{
                        showHuangguo=next;searchIndex.reset();
                        if(!next){sourceFilter=-1;searchItems.erase(std::remove_if(searchItems.begin(),searchItems.end(),
                            [](const auto& item){return item.sourceName=="黄果短剧";}),searchItems.end());}
                        if(!next&&categories[category].kind==10){category=2;page=1;loadBrowse();}
                        message=next?"已显示热播短剧，位于热播剧集之后":"已隐藏黄果短剧页面和搜索来源";
                    }
                }else if(row==11){
                    if(!netReady)message="网络尚未就绪";
                    else{
                        net::OnlineUpdater updater(http,youtube.currentProxy(),installedNroPath(argc>0?argv[0]:nullptr));
                        if(!updater.start())message="无法启动更新检查";
                        else{
                            while(appletMainLoop()){
                                padUpdate(&pad);
                                if((padGetButtonsDown(&pad)&HidNpadButton_B)&&!updater.done())updater.cancel();
                                SDL_SetRenderDrawColor(r,18,24,38,255);SDL_RenderClear(r);
                                uiText.draw("OKSwitch · 在线更新",65,55,1100,true);
                                uiText.drawLines(updater.message(),65,180,1120,3);
                                uiText.draw(std::to_string(updater.percent())+"%",65,250,500,true);
                                uiText.draw(updater.done()?(updater.staged()?"A 退出并安装":"A 返回设置"):"B 暂停下载",65,650,1100,true);
                                SDL_RenderPresent(r);
                                if(updater.done()&&(padGetButtonsDown(&pad)&HidNpadButton_A)){
                                    if(updater.staged()){
                                        if(!envHasNextLoad())message="当前启动器不支持自动安装，请手动替换 NRO";
                                        else{
                                            const std::string args=updater.stagedPath()+" --apply-update "+updater.installedPath()+" "+updater.expectedHash();
                                            const Result rc=envSetNextLoad(updater.stagedPath().c_str(),args.c_str());
                                            if(R_FAILED(rc))message="无法启动安装程序："+std::to_string(rc);
                                            else exitForUpdate=true;
                                        }
                                    }
                                    break;
                                }
                                SDL_Delay(32);
                            }
                            if(!updater.done())updater.cancel();
                            updater.join();
                            if(message.empty()||!updater.staged()||exitForUpdate)message=updater.message();
                            if(exitForUpdate)break;
                        }
                    }
                }else{
                    std::string candidate=sourceConfigUrl;bool apply=row==8||row==9;
                    if(row==7)apply=keyboard(candidate,"Video source URL","Enter http:// or https:// configuration URL");
                    if(row==9)candidate=defaultSourceUrl;
                    if(apply){
                        if(row==8&&candidate.empty())message="请先设置视频源地址";
                        else if((!candidate.empty()&&candidate.rfind("https://",0)!=0&&candidate.rfind("http://",0)!=0)||candidate.find_first_of(" \r\n\t")!=std::string::npos)message="请输入完整的 http:// 或 https:// 配置地址";
                        else if(!saveSourceUrl(candidate))message="地址保存失败，请检查 SD 卡";
                        else{sourceConfigUrl=candidate;if(!candidate.empty()){sourceConfigLoader.request(candidate);status="正在加载视频源配置...";}else status="已清除视频源地址";break;}
                    }
                }
            }
        }
        if(accountAction)refreshAccountFlags();
        const bool logged[]={quarkSaved,baiduSaved,miguSaved,youtube.signedIn()};
        SDL_SetRenderDrawColor(r,18,24,38,255);SDL_RenderClear(r);uiText.draw("设置 · 账号、播放与视频源",60,32,1000,true);
        for(int i=0;i<12;++i){SDL_Rect box{60,77+i*44,1160,40};SDL_SetRenderDrawColor(r,i==row?55:28,i==row?150:46,i==row?125:68,255);SDL_RenderFillRect(r,&box);uiText.draw(names[i],85,box.y+7,350,true);
            uiText.draw(i<4?(logged[i]?"已有登录信息":i==3&&!youtubeConfigured?"未配置配对码客户端":"未登录"):i==4?(autoPlayNext?"开启":"关闭"):i==5?(!youtubeSubscriptionName.empty()?"当前使用订阅节点":subscriptionBoot.thread?"订阅连接中":youtubeProxyUrl.empty()?"直连（不使用代理）":youtubeProxyUrl):i==6?(youtubeSubscriptionUrl.empty()?"未配置":subscriptionBoot.thread?"正在连接...":youtubeSubscriptionName.empty()?"已配置 · 未连接":"已启用 · "+youtubeSubscriptionName):i==7?(sourceConfigUrl.empty()?"未配置":sourceConfigUrl):i==8?"立即更新来源列表":i==9?"清除已保存的地址":i==10?(showHuangguo?"显示":"隐藏（默认）"):"经当前 YouTube 代理检查和下载",455,box.y+7,740,true);
        }
        uiText.drawLines(settings.backupWarning()?"备份更新失败，请检查 SD 卡 · "+message:message,65,609,1150,2);
        uiText.draw(row==6?"A 选择节点 · Y 扫码设置地址 · X 清除订阅 · B 返回":row==7?"A 手柄输入 · Y 局域网扫码输入 · B 返回":row==3?"A 现有配对 · + 电视端实验 · Y 导入客户端 · X 退出 · B 返回":"上下选择 · A 登录／修改 · X 退出账号 · B 返回",65,665,1150,true);
        if(confirmLogout){SDL_SetRenderDrawColor(r,12,21,32,255);SDL_Rect dialog{240,250,800,200};SDL_RenderFillRect(r,&dialog);std::string title=std::string("退出 ")+names[row]+" 的登录？";uiText.draw(title,(1280-uiText.width(title))/2,290,760,true);uiText.draw("A 确认退出    B 取消",465,375,600,true);}
        SDL_RenderPresent(r);SDL_Delay(16);
    }
    if(categories[category].kind==9&&(youtube.settingsRevision()!=previousRevision
        ||previousIndex!=youtubeSubscriptionIndex||previousSubscription!=youtubeSubscriptionUrl))
        youtubeRefreshPending=true;
    while(appletMainLoop()){
        padUpdate(&pad);
        if(!(padGetButtons(&pad)&(HidNpadButton_B|HidNpadButton_Minus)))break;
        SDL_Delay(8);
    }
};
if(netReady){loadBrowse();if(!sourceConfigUrl.empty())sourceConfigLoader.request(sourceConfigUrl);}
auto playMiguLive=[&](const media::MiguLiveMatch& match){
    status="咪咕 · 正在获取 "+match.title+" 直播...";
    SDL_SetRenderDrawColor(r,18,24,38,255);SDL_RenderClear(r);uiText.draw("OKSwitch | "+status,40,22);SDL_RenderPresent(r);
    int qualityIndex=1;
    constexpr int qualityRates[]={2,3,4};
    auto stream=migu.playbackLive(match,qualityRates[qualityIndex]);
    if(!stream.succeeded&&stream.error.code==cloud::ProviderErrorCode::AuthenticationRequired){
        if(miguSignIn())stream=migu.playbackLive(match,qualityRates[qualityIndex]);
    }
    if(!stream.succeeded){liveError=stream.error.message;status="咪咕直播 · "+liveError;}
    else{
        liveError.clear();auto showPlayerStatus=[&](const std::string& message){SDL_SetRenderDrawColor(r,8,13,22,255);SDL_RenderClear(r);uiText.draw(message,30,24,1220,true);SDL_RenderPresent(r);};
        cloud::PlaybackSource previousStream;
        int previousQualityIndex=-1;
        while(true){
            media::PlaybackOptions options;options.displayTitle=match.title;options.openSettings=openSettings;
            options.liveQualityLabels={"标清 · 540P","高清 · 720P","蓝光 · 1080P（可能需会员）"};
            options.currentQualityIndex=qualityIndex;
            if(!stream.value.accessNotice.empty())options.displayTitle+=" · "+stream.value.accessNotice;
            options.measureText=[&](const std::string& value){return uiText.width(value);};
            auto played=media::VideoPlayer::play(r,stream.value,options,showPlayerStatus,[&](const std::string& value,int x,int y,int width){uiText.draw(value,x,y,width,true);});
            if(played.requestedQualityIndex<0){
                if(!played.opened&&previousQualityIndex>=0){
                    showPlayerStatus("新画质无法播放，恢复原画质");
                    stream.value=std::move(previousStream);qualityIndex=previousQualityIndex;
                    previousQualityIndex=-1;continue;
                }
                status=played.error.empty()?"已退出咪咕直播":played.error;break;
            }
            const int requested=played.requestedQualityIndex;
            showPlayerStatus("咪咕 · 正在切换画质...");
            auto next=migu.playbackLive(match,qualityRates[requested]);
            if(next.succeeded){previousStream=stream.value;previousQualityIndex=qualityIndex;
                stream=std::move(next);qualityIndex=requested;}
            else showPlayerStatus("画质切换失败，恢复原画质："+next.error.message);
        }
    }
};
int stickDirection=0;Uint32 stickRepeatAt=0;bool historyAHeld=false;Uint32 historyAHoldStarted=0;size_t historyAHoldIndex=0;bool historyDeletePrompt=false;size_t historyDeleteIndex=0;
Uint32 mainButtonRepeatAt=0;int mainButtonDirection=0;
while(appletMainLoop()){padUpdate(&pad);u64 k=padGetButtonsDown(&pad);const u64 heldButtons=padGetButtons(&pad);bool historyOpenRequested=false;
HidAnalogStickState stick=padGetStickPos(&pad,0);int absX=stick.x<0?-stick.x:stick.x,absY=stick.y<0?-stick.y:stick.y;int nextStick=0;
if(absX>16000||absY>16000)nextStick=absX>absY?(stick.x>0?1:2):(stick.y>0?3:4);
Uint32 now=SDL_GetTicks();if(nextStick){bool fire=nextStick!=stickDirection||SDL_TICKS_PASSED(now,stickRepeatAt);if(fire){k|=nextStick==1?HidNpadButton_Right:nextStick==2?HidNpadButton_Left:nextStick==3?HidNpadButton_Up:HidNpadButton_Down;stickRepeatAt=now+(nextStick!=stickDirection?320:110);}stickDirection=nextStick;}else stickDirection=0;
const int nextButton=(heldButtons&HidNpadButton_Up)?-1:(heldButtons&HidNpadButton_Down)?1:0;
if(nextButton&&(nextButton!=mainButtonDirection||SDL_TICKS_PASSED(now,mainButtonRepeatAt))){
    k|=nextButton<0?HidNpadButton_Up:HidNpadButton_Down;
    mainButtonRepeatAt=now+(nextButton!=mainButtonDirection?320:95);
}
mainButtonDirection=nextButton;
finishSubscriptionBoot();
if(k&HidNpadButton_Minus){openSettings();if(exitForUpdate)break;k=0;}
if(youtubeRefreshPending&&view==View::Browse&&categories[category].kind==9){
    youtubeRefreshPending=false;loadBrowse();k=0;
}
if(youtubeHomeWaitingForProxy&&(!subscriptionBoot.thread||subscriptionBoot.done.load())){
    if(view==View::Browse&&categories[category].kind==9&&youtubePage==YouTubePage::Explore)
        requestYoutubeHome();
    else youtubeHomeWaitingForProxy=false;
}
receiveBrowse();
if(view==View::Browse&&categories[category].kind==9){
    media::YouTubeResult result;
    if(youtube.poll(result)){
        youtubeLoading=false;
        if(result.durationOnly){
            for(const auto& item:result.items){
                for(auto& card:browseItems)
                    if(card.detailUrl=="yt:video:"+item.id)card.duration=item.duration;
                for(auto& card:youtubeQueuedCards)
                    if(card.detailUrl=="yt:video:"+item.id)card.duration=item.duration;
            }
        }else if(youtubePlaying){
            youtubePlaying=false;
            if(result.succeeded&&!result.stream.url.empty()){
                // Free the proxy for media before starting video and audio range requests.
                posters.clear();
                auto showPlayerStatus=[&](const std::string& message){SDL_SetRenderDrawColor(r,8,13,22,255);SDL_RenderClear(r);uiText.draw(message,30,24,1220,true);SDL_RenderPresent(r);};
                media::PlaybackOptions options;options.displayTitle=youtubePendingTitle
                    +(result.videoHeight>0?" · "+std::to_string(result.videoHeight)+"p":"");options.openSettings=openSettings;
                options.measureText=[&](const std::string& value){return uiText.width(value);};
                if(const auto* previous=youtubeHistory.find(youtubePendingItem.detailUrl.substr(9)))
                    if(previous->durationSeconds<=0||previous->positionSeconds<previous->durationSeconds-15)options.resumeSeconds=previous->positionSeconds;
                if(youtubeRecovery.resumeSeconds>=0)options.resumeSeconds=youtubeRecovery.resumeSeconds;
                auto recordWatch=[&youtubeHistory,id=youtubePendingItem.detailUrl.substr(9),item=youtubePendingItem]
                        (const media::PlaybackResult& snapshot){
                    media::YouTubeHistoryEntry entry;
                    entry.id=id;entry.title=item.title;entry.channel=item.sourceName;entry.thumbnail=item.posterUrl;
                    entry.positionSeconds=snapshot.completed?0:snapshot.positionSeconds;
                    entry.durationSeconds=snapshot.durationSeconds;entry.updatedAt=std::time(nullptr);
                    return youtubeHistory.record(entry);
                };
                options.onProgress=recordWatch;
                auto playYoutube=[&](const cloud::PlaybackSource& stream){
                    return media::VideoPlayer::play(r,stream,options,showPlayerStatus,
                        [&](const std::string& value,int x,int y,int width){uiText.draw(value,x,y,width,true);});
                };
                auto played=playYoutube(result.stream);
                bool historySaved=!played.presented || recordWatch(played);
                using Recovery=media::YouTubeRecovery::Action;
                int currentHeight=result.videoHeight;
                auto recovery=youtubeRecovery.after(played,options.resumeSeconds,!result.fallbackStream.url.empty());
                if(recovery==Recovery::Fallback){
                    currentHeight=result.fallbackHeight;
                    options.resumeSeconds=youtubeRecovery.resumeSeconds;
                    showPlayerStatus("线路中断，从 "+std::to_string((int)options.resumeSeconds)
                        +" 秒尝试 "+std::to_string(currentHeight)+"p 备用线路 · B 取消");
                    options.displayTitle=youtubePendingTitle+" · "+std::to_string(currentHeight)+"p";
                    played=playYoutube(result.fallbackStream);
                    if(played.presented)historySaved=recordWatch(played);
                    recovery=youtubeRecovery.after(played,options.resumeSeconds,false);
                }
                // Consume the player's button events before handling tab switching.
                padUpdate(&pad);k=0;
                if(recovery==Recovery::Refresh){
                    youtube.playback(youtubePendingItem.detailUrl.substr(9),currentHeight);
                    youtubeLoading=true;youtubePlaying=true;
                    status="YouTube · 正在刷新播放地址，从 "+std::to_string((int)youtubeRecovery.resumeSeconds)+" 秒续播...";
                }else{
                    status=played.error.empty()?"YouTube · 已退出播放":played.error;
                    if(!historySaved)status+=" · 本机历史保存失败";
                }
            }else status="YouTube · "+result.error;
        }else if(result.succeeded){
            // Do not cancel an avatar that is already in flight alongside this feed.
            browseItems.clear();youtubeQueuedCards.clear();selected=0;
            if(youtubePage==YouTubePage::Explore){youtubeAccountHome=result.message.rfind("账号推荐",0)==0;youtubeSubscriptionHome=result.message.rfind("推荐暂不可用",0)==0;}
            if(youtubePage==YouTubePage::History)youtubeAccountHistory=result.message.rfind("账号观看历史",0)==0;
            for(const auto& item:result.items){media::SearchResult card;card.title=item.title;card.sourceName=item.channel;
                card.posterUrl=item.thumbnail;card.duration=item.duration;
                card.detailUrl=std::string(item.isChannel?"yt:channel:":"yt:video:")+item.id;
                browseItems.push_back(std::move(card));}
            youtube.durations(result.items);
            if(youtubePage==YouTubePage::Explore&&youtubeActiveNav==1&&youtube.signedIn()&&!youtubeAccountHome){
                size_t inserted=0;
                for(const auto& watched:youtubeHistory.items()){
                    if(inserted>=3)break;
                    if(std::any_of(browseItems.begin(),browseItems.end(),[&](const auto& card){return card.detailUrl=="yt:video:"+watched.id;}))continue;
                    media::SearchResult card;card.title=watched.title;card.sourceName="最近观看 · "+watched.channel;
                    card.posterUrl=watched.thumbnail;card.duration=watched.durationSeconds>0?std::to_string((int)watched.durationSeconds/60)+":"+(watched.durationSeconds-(int)watched.durationSeconds/60*60<10?"0":"")+std::to_string((int)watched.durationSeconds%60):"";card.detailUrl="yt:video:"+watched.id;
                    browseItems.insert(browseItems.begin()+inserted,std::move(card));++inserted;
                }
            }
            if(youtubePage==YouTubePage::Explore&&youtubeActiveNav==1&&browseItems.size()>6){
                youtubeQueuedCards.assign(std::make_move_iterator(browseItems.begin()+6),
                    std::make_move_iterator(browseItems.end()));
                browseItems.resize(6);
            }
            status="YouTube · "+result.message;
        }else if(youtubePage==YouTubePage::History)status="YouTube · 本机观看历史 · 账号历史不可用（"+result.error+"）";
        else{if(youtubePage==YouTubePage::Explore){youtubeAccountHome=false;youtubeSubscriptionHome=false;}status="YouTube · "+result.error;}
    }
}

if(miguPlaybackLoading&&(k&HidNpadButton_B)){miguPlaybackLoader.cancel();miguPlaybackLoading=false;status="已取消获取视频";k=0;}
cloud::ProviderResult<cloud::PlaybackSource> miguStream;
if(miguPlaybackLoader.poll(miguStream)&&miguPlaybackLoading){
    miguPlaybackLoading=false;
    if(!miguStream.succeeded&&miguStream.error.code==cloud::ProviderErrorCode::AuthenticationRequired){
        if(miguSignIn()&&miguPlaybackLoader.start(pendingMiguClip)){miguPlaybackLoading=true;status="咪咕 · 已登录，重新获取视频 · B 立即返回";}
        else status="咪咕 · 登录未完成";
    }else if(!miguStream.succeeded){liveError=miguStream.error.message;status="咪咕 · "+liveError;}
    else{
        liveError.clear();auto showPlayerStatus=[&](const std::string& message){SDL_SetRenderDrawColor(r,8,13,22,255);SDL_RenderClear(r);uiText.draw(message,30,24,1220,true);SDL_RenderPresent(r);};
        media::PlaybackOptions options;options.displayTitle=pendingMiguClip.title;options.measureText=[&](const std::string& value){return uiText.width(value);};options.openSettings=openSettings;
        auto played=media::VideoPlayer::play(r,miguStream.value,options,showPlayerStatus,[&](const std::string& value,int x,int y,int width){uiText.draw(value,x,y,width,true);});
        status=played.error.empty()?"已退出咪咕视频":played.error;
    }
    k=0;
}
if(miguPlaybackLoading)k=0;
// Cancel before polling, so a completion on the same frame cannot reopen the list.
if(miguClipsLoading&&(k&HidNpadButton_B)){miguClipsLoader.cancel();miguClipsLoading=false;selected=miguMatchSelected;status="已取消加载赛事视频";k=0;}
media::MiguResult<media::MiguClip> clipsResult;
if(miguClipsLoader.poll(clipsResult)&&miguClipsLoading){
    miguClipsLoading=false;
    if(clipsResult.succeeded){miguClips=std::move(clipsResult.items);miguClipFocus=true;selected=0;status="咪咕 · 选择全场集锦或回放";}
    else status="咪咕 · "+clipsResult.error;
}
if(miguClipsLoading)k=0;
media::MiguResult<media::MiguMatch> scheduleResult;std::string scheduleDirection;
if(miguScheduleLoader.poll(scheduleResult,scheduleDirection)&&view==View::Browse&&categories[category].kind==8&&miguMatchFocus){
    miguRefreshAt=SDL_GetTicks()+60000;
    if(!scheduleResult.succeeded){status="咪咕中超 · "+scheduleResult.error; miguScheduleRetryAt=SDL_GetTicks()+5000;}
    else if(scheduleDirection.empty()){
        const bool wasLoaded=!miguSchedule.empty();
        const bool allButton=wasLoaded&&!miguScheduleFocus&&selected==miguMatches.size();
        const std::string keep=selected<miguMatches.size()?miguMatches[selected].id:"";
        for(auto& match:scheduleResult.items){auto it=std::find_if(miguSchedule.begin(),miguSchedule.end(),[&](const auto& old){return old.id==match.id;});if(it==miguSchedule.end())miguSchedule.push_back(std::move(match));else *it=std::move(match);}
        sortMiguMatches(miguSchedule);miguOverview.clear();
        auto upcoming=std::find_if(miguSchedule.begin(),miguSchedule.end(),[](const auto& m){return m.status!=2;});
        size_t pivot=(size_t)(upcoming-miguSchedule.begin());size_t begin=pivot>3?pivot-3:0;
        for(size_t i=begin;i<std::min(miguSchedule.size(),pivot+12);++i)miguOverview.push_back(miguSchedule[i]);
        miguMatches=miguScheduleFocus?filteredMiguSchedule():miguOverview;selected=0;
        auto focus=std::find_if(miguMatches.begin(),miguMatches.end(),[&](const auto& m){return m.id==keep;});
        if(focus!=miguMatches.end())selected=(size_t)(focus-miguMatches.begin());
        if(allButton)selected=miguMatches.size();
        if(!wasLoaded)status="咪咕中超 · A 打开比赛 · 底部查看全部赛程";
    }else{
        const std::string keep=selected<miguMatches.size()?miguMatches[selected].id:"";
        const size_t oldSize=miguSchedule.size();
        for(auto& match:scheduleResult.items)if(std::none_of(miguSchedule.begin(),miguSchedule.end(),[&](const auto& old){return old.id==match.id;}))miguSchedule.push_back(std::move(match));
        sortMiguMatches(miguSchedule);
        if(miguSchedule.size()==oldSize){if(scheduleDirection=="up")miguNoEarlier=true;else miguNoLater=true;}
        if(miguScheduleFocus&&!miguClipFocus){miguMatches=filteredMiguSchedule();auto it=std::find_if(miguMatches.begin(),miguMatches.end(),[&](const auto& m){return m.id==keep;});if(it!=miguMatches.end())selected=(size_t)(it-miguMatches.begin());}
        status=miguSchedule.size()==oldSize?"咪咕中超 · 官网暂无更多该方向赛程":"咪咕中超 · 已加载 "+std::to_string(miguSchedule.size())+" 场比赛";
    }
}

if(view==View::Browse&&categories[category].kind==8&&footballMatchFocus&&miguMatchFocus&&!miguClipFocus&&!miguClipsLoading&&!miguSchedule.empty()&&!miguScheduleLoader.busy()&&SDL_TICKS_PASSED(SDL_GetTicks(),miguRefreshAt)){
    if(miguScheduleLoader.start())miguRefreshAt=SDL_GetTicks()+60000;
}
media::SourceConfigResult configuredSources;if(sourceConfigLoader.poll(configuredSources)){
    if(configuredSources.livePlaylists){
        const std::string keep=cctvChannelFocus&&selected<cctvChannels.size()?cctvChannels[selected].id:"";
        cctvChannels=cctv.channels();
        for(auto& channel:configuredSources.liveChannels)cctvChannels.push_back(std::move(channel));
        sortLiveChannels();
        if(!keep.empty()){auto it=std::find_if(cctvChannels.begin(),cctvChannels.end(),[&](const auto& channel){return channel.id==keep;});
            if(it!=cctvChannels.end())selected=(size_t)(it-cctvChannels.begin());}
    }
    if(configuredSources.succeeded)configuredSiteCount=configuredSources.totalSites;
    if(!configuredSources.footballSources.empty()){footballSources=std::move(configuredSources.footballSources);if(std::find(footballSources.begin(),footballSources.end(),"电视频道")==footballSources.end())footballSources.insert(footballSources.begin(),"电视频道");}
    footballSources.erase(std::remove_if(footballSources.begin(),footballSources.end(),[](const std::string& name){return name.find("飞球")!=std::string::npos;}),footballSources.end());
    for(auto& name:footballSources)if(name=="咪咕")name="咪咕中超";
    if(std::find(footballSources.begin(),footballSources.end(),"咪咕中超")==footballSources.end())footballSources.insert(footballSources.begin()+std::min<size_t>(1,footballSources.size()),"咪咕中超");
    if(std::find(footballSources.begin(),footballSources.end(),"咪咕精选赛事")==footballSources.end())footballSources.insert(footballSources.begin()+std::min<size_t>(1,footballSources.size()),"咪咕精选赛事");
    if(configuredSources.succeeded){sources=std::move(configuredSources.sources);searchIndex.reset();sourceConfigOnline=true;sourceFilter=-1;}
    if(status=="正在加载视频源配置...")status=configuredSources.succeeded?"视频源已更新 · "+std::to_string(sources.size())+" 个可用来源":"视频源加载失败，保留原来源 · "+configuredSources.error;
}
media::SearchProgress searchProgress;if(searchLoader.poll(searchProgress)&&searchPending){
    for(auto& item:searchProgress.items)searchItems.push_back(std::move(item));
    for(auto& source:searchProgress.sourceStatus)searchSourceStatus.push_back(std::move(source));
    // Results stay in arrival order. SearchIndex merges the score-sorted
    // indices of the new batch without moving the underlying cards.
    if(searchProgress.done){searchPending=false;status=searchItems.empty()?(searchProgress.error.empty()?"没有找到资源":searchProgress.error):"找到 "+std::to_string(searchItems.size())+" 个资源";}
    else status="正在搜索资源 · "+std::to_string(searchProgress.finished)+" / "+std::to_string(searchProgress.total)+" · 已找到 "+std::to_string(searchItems.size())+" 个";
}
media::SearchResponse hotResult;media::CatalogLoader::State hotState{};
if(hotSearchLoader.poll(hotResult,&hotState)){
    hotSearchLoading=hotState==media::CatalogLoader::State::Refreshing;
    const bool idleSearch=view==View::SearchHome&&!youtubeSearchMode&&searchInput.empty();
    if(hotResult.succeeded){
        hotSearches.clear();
        for(const auto& item:hotResult.items)if(hotSearches.size()<15)hotSearches.push_back(item.title);
        if(idleSearch&&!suggestionFocus){
            searchSuggestions=searchHistory;
            for(const auto& title:hotSearches)
                if(searchSuggestions.size()<10&&std::find(searchSuggestions.begin(),searchSuggestions.end(),title)==searchSuggestions.end())
                    searchSuggestions.push_back(title);
            status="搜索";
        }
    }else if(idleSearch)status=hotResult.error.empty()?"热搜加载失败":hotResult.error;
}
if(view==View::SearchHome&&!youtubeSearchMode&&!searchInput.empty()&&suggestionDue&&SDL_TICKS_PASSED(SDL_GetTicks(),suggestionDue)){lastSuggestionQuery=searchInput;suggestionLoader.request("okswitch:suggest:"+searchInput);suggestionDue=0;suggestionLoading=true;status="正在联想片名...";}
media::SearchResponse suggestionResult;if(suggestionLoader.poll(suggestionResult)){suggestionLoading=false;if(view==View::SearchHome&&!youtubeSearchMode&&lastSuggestionQuery==searchInput){searchSuggestions.clear();if(suggestionResult.succeeded)for(const auto& item:suggestionResult.items)searchSuggestions.push_back(item.title);suggestionSelected=0;suggestionFocus=false;status=searchSuggestions.empty()?"没有联想结果":"选择候选片名，或继续输入";}}
media::SearchResult loadedItem;media::DetailResponse loadedDetail;
if(detailLoader.poll(loadedItem,loadedDetail)&&resourceLoading){
    resourceLoading=false;
    if(!loadedDetail.succeeded){
        status=loadedDetail.error.empty()?"详情加载失败":loadedDetail.error;
        if(pendingHistoryResume&&loadedItem.detailUrl==pendingHistoryResume->item.detailUrl){
            const std::string title=pendingHistoryResume->item.title;
            runSearch(title);status="原来源详情失效，已搜索同剧其他来源 · 选中后继续播放";
        }
    }
    else{
        rememberPage();detailItem=std::move(loadedItem);detailAction=-1;summaryOpen=false;detailFieldOpen=false;detail=std::move(loadedDetail.detail);detailSource=detailItem.sourceName;activeShare=0;selected=0;
        if(detail.posterUrl.empty())detail.posterUrl=detailItem.posterUrl;
        view=View::Shares;cloudItems.clear();dirs.clear();
        if(detail.shares.empty()){status="没有可用的播放线路";if(pendingHistoryResume)continueHistoryResume();}
        else if(pendingHistoryResume){historyLineStart=0;historyLinesTried=0;for(size_t i=0;i<detail.shares.size();++i)if(cleanUrl(detail.shares[i].url)==cleanUrl(pendingHistoryResume->shareUrl)){historyLineStart=i;break;}status="正在恢复上次播放线路...";continueHistoryResume();}
        else{status="详情已加载，正在自动加载首条线路...";autoTryingLines=true;autoTryLine=0;autoOpenFirstShare=true;autoOpenShareAt=SDL_GetTicks()+1;}
    }
}
cloud::CloudLineResult loadedLine;
if(cloudLineLoader.poll(loadedLine)&&lineLoading){
    lineLoading=false;
    activeCloud=loadedLine.baidu?CloudKind::Baidu:CloudKind::Quark;
    if(loadedLine.succeeded){
        activeShare=loadedLine.index;
        session=std::move(loadedLine.session);cloudItems=std::move(loadedLine.items);sortCloudEntries(cloudItems);dirs=std::move(loadedLine.directories);selected=0;view=View::Files;
        status="线路 "+std::to_string(activeShare+1)+" / "+std::to_string(detail.shares.size())+" · 已加载 "+std::to_string(cloudItems.size())+" 个文件或文件夹";
        autoTryingLines=false;
        if(pendingHistoryResume){if(auto index=resumeEpisodeIndex(*pendingHistoryResume)){selected=*index;status="已定位上次观看的 "+cloudItems[selected].name+" · 按 A 继续";}else continueHistoryResume();}
    }else{
        status="线路 "+std::to_string(loadedLine.index+1)+" 加载失败："+loadedLine.error;
        const bool baiduSessionInvalid=loadedLine.baidu&&(
            loadedLine.error.find("登录状态无效")!=std::string::npos
            ||loadedLine.error.find("重新扫码")!=std::string::npos
            ||loadedLine.error.find("会话不完整")!=std::string::npos);
        if(baiduSessionInvalid){
            autoTryingLines=false;activeCloud=CloudKind::Baidu;
            pendingLoginLine=loadedLine.index;
            baiduLogin.invalidate();baidu.setSession({});baiduLoginApplied=false;
            baiduLogin.start();playerFullscreen=true;
            status="已清除旧的百度登录状态，请扫描新二维码，成功后将自动重试线路";
        }else if(pendingHistoryResume){continueHistoryResume();}
        else if(autoTryingLines&&loadedLine.index+1<detail.shares.size()){
            autoTryLine=loadedLine.index+1;autoOpenFirstShare=true;autoOpenShareAt=SDL_GetTicks()+50;
        }else autoTryingLines=false;
    }
}
loginView=quarkLogin.snapshot();
if(loginView.authenticated&&!loginApplied){quark.setSession(loginView.session);loginApplied=true;}
baiduLoginView=baiduLogin.snapshot();
if(baiduLoginView.authenticated&&!baiduLoginApplied){
    baidu.setSession(baiduLoginView.session);baiduLoginApplied=true;
    status=pendingLoginFileId.empty()?"百度网盘登录成功":"百度网盘登录成功，正在继续播放...";
    if(playerFullscreen&&activeCloud==CloudKind::Baidu)playerFullscreen=false;
    if(pendingLoginLine<detail.shares.size()){
        const size_t line=pendingLoginLine;pendingLoginLine=SIZE_MAX;
        status="百度网盘登录成功，正在自动加载线路和剧集...";
        openDetailLine(line);
    }
}
auto detailFields=makeDetailFields();
SDL_Event event;
while(SDL_PollEvent(&event)){
    if(event.type==SDL_MOUSEBUTTONDOWN&&event.button.button==SDL_BUTTON_LEFT&&(view==View::Files||view==View::Shares)&&!summaryOpen&&!detailFieldOpen){
        int width=1280,height=720;SDL_GetWindowSize(w,&width,&height);
        int mx=width?event.button.x*1280/width:0,my=height?event.button.y*720/height:0;
        bool openedField=false;
        for(size_t i=0;i<detailFields.size();++i){const auto& field=detailFields[i];if(field.overflow&&mx>=field.button.x&&mx<field.button.x+field.button.w&&my>=field.button.y&&my<field.button.y+field.button.h){detailFieldTitle=field.title;detailFieldText=field.text;detailFieldScroll=0;detailFieldOpen=true;detailAction=3+(int)i;openedField=true;k=0;break;}}
        if(!openedField&&(playerFullscreen||(mx>=30&&mx<460&&my>=75&&my<300))){playerFullscreen=true;startCloudLogin(activeCloud==CloudKind::Baidu);k=0;}
    }
}
if(playerFullscreen){
    if(k&HidNpadButton_B){playerFullscreen=false;pendingLoginFileId.clear();pendingLoginLine=SIZE_MAX;}
    else if(k&HidNpadButton_A)startCloudLogin(activeCloud==CloudKind::Baidu);
    k=0;
}

if(historyDeletePrompt){
    if(k&HidNpadButton_A){
        const auto cards=historyCards();
        if(historyDeleteIndex<cards.size()){
            const std::string detailUrl=cards[historyDeleteIndex]->item.detailUrl;
            if(playbackHistory.removeSeries(detailUrl)){
                status="已删除观看记录";
                const size_t remaining=historyCards().size();
                if(selected>=remaining)selected=remaining?remaining-1:0;
            }else status="删除观看记录失败";
        }
        historyDeletePrompt=false;
    }else if(k&HidNpadButton_B)historyDeletePrompt=false;
    k=0;
}else if(view==View::History){
    if(k&HidNpadButton_A){historyAHeld=true;historyAHoldStarted=SDL_GetTicks();historyAHoldIndex=selected;k&=~HidNpadButton_A;}
    if(historyAHeld){
        if(!(heldButtons&HidNpadButton_A)){
            if(SDL_GetTicks()-historyAHoldStarted<650&&historyAHoldIndex<historyCards().size()){
                selected=historyAHoldIndex;historyOpenRequested=true;
            }
            historyAHeld=false;
        }else if(SDL_GetTicks()-historyAHoldStarted>=650){
            historyDeleteIndex=historyAHoldIndex;historyDeletePrompt=historyDeleteIndex<historyCards().size();historyAHeld=false;
        }
        k=0;
    }
}else historyAHeld=false;

if(view==View::Browse&&categories[category].kind==8&&miguScheduleFocus&&miguMatchFocus&&!miguClipFocus){
    if(!miguTeamPicker&&(k&HidNpadButton_Y)){
        miguTeams={{"","全部球队"}};
        auto addTeam=[&](const std::string& id,const std::string& name){if(!id.empty()&&std::none_of(miguTeams.begin(),miguTeams.end(),[&](const auto& t){return t.first==id;}))miguTeams.emplace_back(id,name);};
        for(const auto& match:miguSchedule){addTeam(match.homeId,match.home);addTeam(match.awayId,match.away);}
        miguTeamSelected=0;for(size_t i=0;i<miguTeams.size();++i)if(miguTeams[i].first==miguTeamId)miguTeamSelected=i;
        miguTeamPicker=true;k=0;
    }else if(miguTeamPicker){
        if((k&HidNpadButton_Up)&&miguTeamSelected>=2)miguTeamSelected-=2;
        if((k&HidNpadButton_Down)&&miguTeamSelected+2<miguTeams.size())miguTeamSelected+=2;
        if((k&HidNpadButton_Left)&&miguTeamSelected%2)--miguTeamSelected;
        if((k&HidNpadButton_Right)&&miguTeamSelected%2==0&&miguTeamSelected+1<miguTeams.size())++miguTeamSelected;
        if(k&HidNpadButton_A){miguTeamId=miguTeams[miguTeamSelected].first;miguTeamName=miguTeams[miguTeamSelected].second;miguMatches=filteredMiguSchedule();selected=0;miguTeamPicker=false;status="咪咕中超 · "+miguTeamName;}
        else if(k&(HidNpadButton_B|HidNpadButton_Y))miguTeamPicker=false;
        k=0;
    }
}
if(summaryOpen){
    auto lines=summaryLines(detail.description);size_t maxScroll=lines.size()>10?lines.size()-10:0;
    if((k&HidNpadButton_Down)&&summaryScroll<maxScroll)++summaryScroll;
    if((k&HidNpadButton_Up)&&summaryScroll)--summaryScroll;
    if(k&(HidNpadButton_B|HidNpadButton_A))summaryOpen=false;
    k=0;
}else if(view==View::Shares||view==View::Files){
    if(k&HidNpadButton_Y){summaryOpen=true;summaryScroll=0;k=0;}
    else if(k&HidNpadButton_X){toggleFavorite();k=0;}
    else if(detailAction>=0){
        if(detailAction<3){
        if(k&HidNpadButton_Left)detailAction=detailAction==1?0:2;
        if(k&HidNpadButton_Right)detailAction=detailAction==2?0:1;
        if(k&HidNpadButton_Up)for(int i=(int)detailFields.size()-1;i>=0;--i)if(detailFields[i].overflow){detailAction=3+i;break;}
        if(k&HidNpadButton_A){if(detailAction==2){playerFullscreen=true;startCloudLogin(activeCloud==CloudKind::Baidu);}else if(detailAction==0){summaryOpen=true;summaryScroll=0;}else toggleFavorite();}
        if(k&HidNpadButton_Down)detailAction=-1;
        }else{
            int fieldIndex=detailAction-3;
            if(k&HidNpadButton_Up)for(int i=fieldIndex-1;i>=0;--i)if(detailFields[i].overflow){detailAction=3+i;break;}
            if(k&HidNpadButton_Down){detailAction=0;for(size_t i=fieldIndex+1;i<detailFields.size();++i)if(detailFields[i].overflow){detailAction=3+(int)i;break;}}
            if((k&HidNpadButton_A)&&fieldIndex>=0&&fieldIndex<(int)detailFields.size()){detailFieldTitle=detailFields[fieldIndex].title;detailFieldText=detailFields[fieldIndex].text;detailFieldScroll=0;detailFieldOpen=true;}
        }
        // Keep shoulder-button events available for the line switch handler
        // even while focus is on Summary/Favorite/QR actions.
        k&=(HidNpadButton_B|HidNpadButton_L|HidNpadButton_R);
    }else if((k&HidNpadButton_Up)&&(selected<2||view==View::Shares)){detailAction=0;k=0;}
}

if(view==View::Browse&&categories[category].kind==9){
    if(!youtubeNavFocus&&(k&HidNpadButton_Left)&&(browseItems.empty()||selected%3==0)){
        youtubeNavFocus=true;youtubeNavSelected=youtubeActiveNav;k&=~HidNpadButton_Left;
    }
    if(youtubeNavFocus){
        if((k&HidNpadButton_Up)&&youtubeNavSelected>0)--youtubeNavSelected;
        if((k&HidNpadButton_Down)&&youtubeNavSelected<5)++youtubeNavSelected;
        if(k&(HidNpadButton_Right|HidNpadButton_B))youtubeNavFocus=false;
        if(k&HidNpadButton_A){
            if(youtubeNavSelected==0){openSearchHome();youtubeNavFocus=false;}
            else if(youtubeNavSelected==5){
                openSettings();if(exitForUpdate)break;
                youtubeNavFocus=false;youtubeNavSelected=youtubeActiveNav;
                if(youtubeRefreshPending)loadBrowse();
            }
            else if(youtubeNavSelected==4){
                youtube.cancel();youtubeLoading=false;youtubePlaying=false;youtubeAccountHistory=false;youtubePage=YouTubePage::History;
                youtubeActiveNav=4;youtubeQueuedCards.clear();youtubeHomeWaitingForProxy=false;
                browseItems.clear();posters.clear();selected=0;
                for(const auto& watched:youtubeHistory.items()){
                    media::SearchResult card;card.title=watched.title;card.sourceName=watched.channel;
                    card.posterUrl=watched.thumbnail;card.detailUrl="yt:video:"+watched.id;
                    if(watched.durationSeconds>0){const int length=(int)watched.durationSeconds;
                        char value[32]{};if(length>=3600)std::snprintf(value,sizeof(value),"%d:%02d:%02d",length/3600,(length/60)%60,length%60);
                        else std::snprintf(value,sizeof(value),"%d:%02d",length/60,length%60);
                        card.duration=value;}
                    browseItems.push_back(std::move(card));
                }
                youtubeNavFocus=false;status="YouTube · 本机观看历史 · "+std::to_string(browseItems.size())+" 个视频";
                if(netReady&&youtube.signedIn()){youtube.accountHistory();youtubeLoading=true;status="YouTube · 正在尝试读取账号历史 · B 取消";}
            }
            else if(!netReady)status="YouTube · 网络尚未就绪";
            else if(youtubeNavSelected==2&&!youtube.signedIn())status="请在设置中登录 YouTube 后查看订阅";
            else{
                youtube.cancel();youtubeHomeWaitingForProxy=false;browseItems.clear();posters.clear();selected=0;youtubePlaying=false;
                youtubeActiveNav=youtubeNavSelected;youtubeQueuedCards.clear();
                youtubePage=youtubeNavSelected==2?YouTubePage::Subscriptions:YouTubePage::Explore;
                if(youtubeNavSelected==2)youtube.subscriptions();else if(youtubeNavSelected==3)youtube.search("热门视频");else requestYoutubeHome();
                if(youtubeNavSelected!=1){youtubeLoading=true;status="YouTube · 正在加载...";}youtubeNavFocus=false;
            }
        }
        k&=~(HidNpadButton_Left|HidNpadButton_Right|HidNpadButton_Up|HidNpadButton_Down|HidNpadButton_A|HidNpadButton_B);
    }
}

if(netReady&&(k&HidNpadButton_Y)&&view==View::Browse&&(category==0||categories[category].kind==9||categories[category].kind==10)){openSearchHome();k=0;}
if(view==View::SearchHome&&youtubeSearchMode&&(k&HidNpadButton_ZR)){
    std::string query=searchInput;
    if(keyboard(query,"YouTube 搜索","输入中文或英文视频名称")&&!query.empty())runSearch(query);
    k=0;
}
if(netReady&&(k&HidNpadButton_Plus)&&view==View::Browse&&categories[category].kind!=8
    &&categories[category].kind!=9&&!resourceLoading){
    status=catalogLoader.refresh()?"正在刷新当前列表...":"目录暂时无法刷新";k=0;
}
if(netReady&&(k&HidNpadButton_ZR)&&view==View::Browse&&categories[category].kind==9
    &&youtubePage==YouTubePage::Explore&&!youtubePlaying){
    youtube.cancel();youtubeNavSelected=1;requestYoutubeHome();
    status="YouTube · 正在刷新账号推荐...";k=0;
}
if(netReady&&(k&HidNpadButton_X)&&view!=View::SearchHome){if(view==View::Browse&&categories[category].kind==9){
    if(youtubePage!=YouTubePage::Explore){youtubeNavSelected=1;youtubePage=YouTubePage::Explore;youtube.cancel();requestYoutubeHome();browseItems.clear();selected=0;}
    else if(!youtube.signedIn())status="YouTube · 在 − 设置中使用配对码登录后可看订阅";
    else{youtubeNavSelected=youtubeActiveNav=2;youtubeQueuedCards.clear();youtubeHomeWaitingForProxy=false;
        youtubePage=YouTubePage::Subscriptions;youtube.cancel();youtube.subscriptions();youtubeLoading=true;browseItems.clear();selected=0;status="YouTube · 正在加载订阅频道...";}
    k=0;
}else if(view==View::Browse&&categories[category].kind==8){
    if(cctvChannelFocus&&selected<cctvChannels.size()){
        const std::string keep=cctvChannels[selected].id;
        const bool added=toggleLiveFavorite(keep);sortLiveChannels();
        auto it=std::find_if(cctvChannels.begin(),cctvChannels.end(),[&](const auto& channel){return channel.id==keep;});
        if(it!=cctvChannels.end())selected=(size_t)(it-cctvChannels.begin());
        status=added?"已收藏频道 · 排在列表前面":"已取消频道收藏";k=0;
    }else if(!miguClipFocus&&!miguLiveFocus)status="体育 · 进入咪咕赛事列表后可按 X 扫码登录";
}else if(view==View::Browse&&categories[category].kind==10){dramaSection=(dramaSection+1)%6;page=1;loadBrowse();k=0;
}else if(view==View::Browse&&(categories[category].kind==4||categories[category].kind==5)){sortIndex=(sortIndex+1)%4;page=1;loadBrowse();}else{std::string u;if(keyboard(u,"Quark share link","Paste https://pan.quark.cn/s/..."))openShare(u);}}
if(view==View::Browse&&!youtubePlaying&&(k&HidNpadButton_L)){do{category=category?category-1:categories.size()-1;}while(!showHuangguo&&categories[category].kind==10);page=1;sortIndex=0;loadBrowse();}
if(view==View::Browse&&!youtubePlaying&&(k&HidNpadButton_R)){do{category=(category+1)%categories.size();}while(!showHuangguo&&categories[category].kind==10);page=1;sortIndex=0;loadBrowse();}
if(view==View::Browse&&categories[category].kind>0&&categories[category].kind<6&&(k&HidNpadButton_ZL)&&page>1){--page;loadBrowse();}
if(view==View::Browse&&categories[category].kind>0&&categories[category].kind<6&&(k&HidNpadButton_ZR)){++page;loadBrowse();}
if(view==View::Browse&&categories[category].kind==10&&dramaSection!=0){
    if((k&HidNpadButton_ZL)&&page>1){--page;loadBrowse();}
    if(k&HidNpadButton_ZR){++page;loadBrowse();}
}
// Keep source identity stable while ranking tabs by the number of results.
auto refreshSearchIndex=[&](){
    if(view!=View::Search)return;
    const auto previous=selected>0&&selected<visibleSearch.size()?visibleSearch[selected]:SIZE_MAX;
    if(!searchIndex.refresh(sources,searchItems,activeSearchKeyword,showHuangguo,sourceFilter))return;
    if(previous!=SIZE_MAX){
        const auto found=std::find(visibleSearch.begin(),visibleSearch.end(),previous);
        if(found!=visibleSearch.end())selected=static_cast<size_t>(found-visibleSearch.begin());
    }
    if(selected>=visibleSearch.size())selected=visibleSearch.empty()?0:visibleSearch.size()-1;
};
refreshSearchIndex();
if(view==View::Search&&(k&(HidNpadButton_L|HidNpadButton_R))){
    int row=0;
    if(sourceFilter>=0){
        const auto found=std::find(sourceOrder.begin(),sourceOrder.end(),static_cast<size_t>(sourceFilter));
        if(found!=sourceOrder.end())row=static_cast<int>(found-sourceOrder.begin())+1;
    }
    const int n=static_cast<int>(sourceOrder.size())+1;
    row=(row+((k&HidNpadButton_R)?1:n-1))%n;
    sourceFilter=row?static_cast<int>(sourceOrder[row-1]):-1;selected=0;
    refreshSearchIndex();
}
if(!lineLoading&&(view==View::Shares||view==View::Files)&&!detail.shares.empty()&&(k&(HidNpadButton_L|HidNpadButton_R))){
    size_t next=(activeShare+((k&HidNpadButton_R)?1:detail.shares.size()-1))%detail.shares.size();
    autoTryingLines=false;
    openDetailLine(next);
}
if(view==View::Browse&&categories[category].kind==9&&youtubePage==YouTubePage::Explore
     &&youtubeActiveNav==1&&!youtubeQueuedCards.empty()
     &&(((k&HidNpadButton_Down)!=0&&selected+3>=browseItems.size())
         ||((k&HidNpadButton_Right)!=0&&selected+1>=browseItems.size()))){
     const size_t next=std::min<size_t>(6,youtubeQueuedCards.size());
     browseItems.insert(browseItems.end(),std::make_move_iterator(youtubeQueuedCards.begin()),
         std::make_move_iterator(youtubeQueuedCards.begin()+next));
     youtubeQueuedCards.erase(youtubeQueuedCards.begin(),youtubeQueuedCards.begin()+next);
 }
 size_t count=view==View::SearchHome?searchSuggestions.size():view==View::History?historyCards().size():view==View::Favorites?favorites.size():view==View::Browse?(categories[category].kind==8?(footballMatchFocus?(cctvChannelFocus?cctvChannels.size():(miguLiveFocus?miguLiveMatches.size():(miguClipFocus?miguClips.size():(miguMatchFocus?miguMatches.size()+(miguScheduleFocus?0:1):footballMatches.size())))):footballSources.size()):browseItems.size()):(view==View::Search?visibleSearch.size():(view==View::Shares?detail.shares.size():cloudItems.size()));if(view==View::Browse&&count){if(categories[category].kind==8){if(k&HidNpadButton_Down)selected=selected+1<count?selected+1:0;if(k&HidNpadButton_Up)selected=selected?selected-1:count-1;}else{if((k&HidNpadButton_Right)&&selected+1<count)++selected;if((k&HidNpadButton_Left)&&selected)--selected;const size_t columns=categories[category].kind==9?3:6;if((k&HidNpadButton_Down)&&selected+columns<count)selected+=columns;if((k&HidNpadButton_Up)&&selected>=columns)selected-=columns;}}else if(view==View::SearchHome){
const std::string rows[]={"1234567890","QWERTYUIOP","ASDFGHJKL","ZXCVBNM"};const int rowLengths[]={10,10,9,7,3};
auto refreshSuggestions=[&](){searchSuggestions.clear();if(youtubeSearchMode)return;auto add=[&](const std::string& title){if(title.empty()||std::find(searchSuggestions.begin(),searchSuggestions.end(),title)!=searchSuggestions.end())return;if(searchInput.empty()||searchScore(title,searchInput)>0)searchSuggestions.push_back(title);};for(const auto& title:searchHistory)add(title);for(const auto& title:hotSearches)add(title);for(const auto& item:homeRecommendations)add(item.title);if(searchSuggestions.size()>10)searchSuggestions.resize(10);if(suggestionSelected>=searchSuggestions.size())suggestionSelected=searchSuggestions.empty()?0:searchSuggestions.size()-1;};
bool changed=false;
if(suggestionFocus){if((k&HidNpadButton_Up)&&suggestionSelected)--suggestionSelected;if((k&HidNpadButton_Down)&&suggestionSelected+1<searchSuggestions.size())++suggestionSelected;if(k&HidNpadButton_Left)suggestionFocus=false;if((k&HidNpadButton_A)&&suggestionSelected<searchSuggestions.size()){std::string keyword=searchSuggestions[suggestionSelected];runSearch(keyword);k=0;}}
else{if((k&HidNpadButton_Up)&&keyboardRow>0){--keyboardRow;keyboardCol=std::min(keyboardCol,rowLengths[keyboardRow]-1);}if((k&HidNpadButton_Down)&&keyboardRow<4){++keyboardRow;keyboardCol=std::min(keyboardCol,rowLengths[keyboardRow]-1);}if((k&HidNpadButton_Left)&&keyboardCol>0)--keyboardCol;if(k&HidNpadButton_Right){if(keyboardCol+1<rowLengths[keyboardRow])++keyboardCol;else if(!searchSuggestions.empty())suggestionFocus=true;}if(k&HidNpadButton_X){if(!searchInput.empty()){searchInput.pop_back();changed=true;}k=0;}if(k&HidNpadButton_A){if(keyboardRow<4){searchInput.push_back(rows[keyboardRow][keyboardCol]);changed=true;}else if(keyboardCol==0){if(!searchInput.empty()){searchInput.pop_back();changed=true;}}else if(keyboardCol==1){searchInput.clear();changed=true;}else if(!searchInput.empty()){std::string keyword=searchInput;runSearch(keyword);}k=0;}}
if(changed){
    refreshSuggestions();
    if(youtubeSearchMode||searchInput.empty()){
        lastSuggestionQuery.clear();suggestionDue=0;suggestionLoading=false;suggestionLoader.cancel();
    }else suggestionDue=SDL_GetTicks()+250;
}
}else if((view==View::Search||view==View::Files||view==View::History||view==View::Favorites)&&count){
int columns=view==View::Search?5:(view==View::Files?2:6);
if((k&HidNpadButton_Right)&&selected+1<count)++selected;
if((k&HidNpadButton_Left)&&selected)--selected;
if((k&HidNpadButton_Down)&&selected+columns<count)selected+=columns;
if((k&HidNpadButton_Up)&&selected>=(size_t)columns)selected-=columns;
}else{if(count&&(k&HidNpadButton_Down))selected=selected+1<count?selected+1:0;if(count&&(k&HidNpadButton_Up))selected=selected?selected-1:count-1;}
if(view==View::Browse&&categories[category].kind==8&&miguMatchFocus&&miguScheduleFocus&&!miguClipFocus&&!miguSchedule.empty()&&!miguScheduleLoader.busy()&&SDL_TICKS_PASSED(SDL_GetTicks(),miguScheduleRetryAt)){
    if((k&HidNpadButton_Up)&&selected<3&&!miguNoEarlier){if(miguScheduleLoader.start(miguSchedule.front().day,"up"))status="咪咕中超 · 正在加载更早比赛...";}
    else if((k&HidNpadButton_Down)&&selected+3>=miguMatches.size()&&!miguNoLater){if(miguScheduleLoader.start(miguSchedule.back().day,"down"))status="咪咕中超 · 正在加载更晚比赛...";}
}
if(resourceLoading&&(k&HidNpadButton_B)){
    detailLoader.cancel();resourceLoading=false;pendingHistoryResume.reset();status="已取消加载影片详情";k=0;
}
// The first A press has already queued the selected item.  Freeze navigation
// until that exact request finishes so further button presses cannot make the
// old result grid look interactive or change the apparent target.
if(resourceLoading)k=0;
bool resumeLoginPlayback=false;
if(!pendingLoginFileId.empty()){
    if((k&HidNpadButton_B)||view!=View::Files||activeCloud!=pendingLoginCloud
        ||session.shareId!=pendingLoginShareId){pendingLoginFileId.clear();}
    else if(activeCloud==CloudKind::Baidu?baiduLoginApplied:loginApplied){
        for(size_t i=0;i<cloudItems.size();++i){
            if(cloudItems[i].id==pendingLoginFileId&&cloudItems[i].type==cloud::EntryType::File){
                selected=i;resumeLoginPlayback=true;playerFullscreen=false;detailAction=-1;
                status="登录成功，正在继续播放...";break;
            }
        }
        pendingLoginFileId.clear();
    }
}
if((k&HidNpadButton_A)&&view==View::Browse&&categories[category].kind==8&&!footballMatchFocus&&selected<footballSources.size()){
    footballSourceSelected=selected;
    cctvChannelFocus=false;miguLiveFocus=false;liveError.clear();
    if(footballSources[selected]=="电视频道"){cctvChannelFocus=true;footballMatchFocus=true;selected=0;status="电视频道 · 选择频道后按 A 播放";}
    else if(footballSources[selected]=="咪咕精选赛事"){
        status="咪咕 · 正在加载精选足球赛事...";SDL_SetRenderDrawColor(r,18,24,38,255);SDL_RenderClear(r);uiText.draw("OKSwitch | "+status,40,22);SDL_RenderPresent(r);
        auto loaded=migu.featuredFootball();
        if(!loaded.succeeded)status="咪咕 · "+loaded.error;
        else{miguLiveMatches=std::move(loaded.items);miguLiveFocus=true;miguMatchFocus=false;miguClipFocus=false;footballMatchFocus=true;selected=0;status="咪咕精选赛事 · 直播中可按 A 播放";}
    }
    else if(footballSources[selected]=="咪咕中超"){
        if(miguScheduleLoader.start()){
            miguScheduleFocus=false;miguNoEarlier=false;miguNoLater=false;miguMatches.clear();miguOverview.clear();miguSchedule.clear();
            miguMatchFocus=true;miguClipFocus=false;footballMatchFocus=true;selected=0;
            status="咪咕中超 · 正在加载近期赛程...";
        }else status="咪咕中超 · 上次请求正在结束，请稍后按 A 重试";
    }
    else if(footballSources[selected].find("飞球")==std::string::npos){status=sourceDisplayLabel(footballSources[selected],true)+" · 协议待接入";}
    else{
        status="飞球体育 · 正在加载足球赛事...";SDL_SetRenderDrawColor(r,18,24,38,255);SDL_RenderClear(r);uiText.draw("OKSwitch | "+status,40,22);SDL_RenderPresent(r);
        auto loaded=football.schedule();
        if(!loaded.succeeded)status="飞球体育 · "+loaded.error;
        else{footballMatches=std::move(loaded.matches);footballMatchFocus=true;selected=0;status="飞球体育 · 已加载 "+std::to_string(footballMatches.size())+" 场，A 播放 · B 返回线路";}
    }
}else if((k&HidNpadButton_A)&&view==View::Browse&&categories[category].kind==8&&footballMatchFocus&&miguMatchFocus&&!miguClipFocus){
    if(!miguScheduleFocus&&selected==miguMatches.size()&&!miguScheduleLoader.busy()){
        miguScheduleFocus=true;miguMatches=filteredMiguSchedule();selected=0;
        auto it=std::find_if(miguMatches.begin(),miguMatches.end(),[](const auto& m){return m.status!=2;});
        if(it!=miguMatches.end())selected=(size_t)(it-miguMatches.begin());
        status="咪咕中超 · 全部赛程 · 上下滚动加载更早／更晚比赛";
    }else if(selected<miguMatches.size()){
        const auto match=miguMatches[selected];miguMatchSelected=selected;miguScheduleLoader.cancel();
        if(match.status!=2){
            media::MiguLiveMatch live;
            live.id=match.liveId;live.title=match.home+" VS "+match.away;
            live.live=true;live.kickoffTime=match.kickoffTime;
            if(live.id.empty()){
                status="咪咕中超 · 正在查找赛前直播间...";
                SDL_SetRenderDrawColor(r,18,24,38,255);SDL_RenderClear(r);uiText.draw("OKSwitch | "+status,40,22);SDL_RenderPresent(r);
                auto featured=migu.featuredFootball();
                if(featured.succeeded){
                    auto found=std::find_if(featured.items.begin(),featured.items.end(),[&](const auto& item){
                        return item.title.find(match.home)!=std::string::npos&&item.title.find(match.away)!=std::string::npos;
                    });
                    if(found!=featured.items.end())live=*found;
                }
            }
            if(live.id.empty())status=match.home+" VS "+match.away+" · 将于 "+match.date+" 开赛，直播间尚未开放";
            else if(!live.live)status=live.title+" · 直播间将于 "+live.startTime.substr(8,2)+":"+live.startTime.substr(10,2)+" 开放";
            else playMiguLive(live);
        }else{
            if(miguClipsLoader.start(match)){miguClipsLoading=true;status="咪咕 · 正在加载赛事视频 · B 立即返回";}
            else status="咪咕 · 上次请求正在结束，请稍后按 A 重试";
        }
    }
}else if((k&HidNpadButton_X)&&view==View::Browse&&categories[category].kind==8&&footballMatchFocus&&(miguMatchFocus||miguLiveFocus)){
    status=miguSignIn()?"咪咕 · 登录成功，可选择视频播放":"咪咕 · 登录未完成";
}else if((k&HidNpadButton_A)&&view==View::Browse&&categories[category].kind==8&&footballMatchFocus&&miguLiveFocus&&selected<miguLiveMatches.size()){
    playMiguLive(miguLiveMatches[selected]);
}else if((k&HidNpadButton_A)&&view==View::Browse&&categories[category].kind==8&&footballMatchFocus&&miguClipFocus&&selected<miguClips.size()){
    pendingMiguClip=miguClips[selected];
    if(miguPlaybackLoader.start(pendingMiguClip)){miguPlaybackLoading=true;liveError.clear();status="咪咕 · 正在获取 "+pendingMiguClip.title+" · B 立即返回";}
    else status="咪咕 · 上次请求正在结束，请稍后按 A 重试";
}else if((k&HidNpadButton_A)&&view==View::Browse&&categories[category].kind==8&&footballMatchFocus&&!miguMatchFocus&&selected<(cctvChannelFocus?cctvChannels.size():footballMatches.size())){
    std::string liveName;
    cloud::ProviderResult<cloud::PlaybackSource> stream;
    if(cctvChannelFocus){liveName=cctvChannels[selected].name;status="正在获取 "+liveName+" 的直播地址...";}
    else{const auto match=footballMatches[selected];liveName=match.home+" VS "+match.away;status="正在获取 "+liveName+" 的直播地址...";}
    SDL_SetRenderDrawColor(r,18,24,38,255);SDL_RenderClear(r);uiText.draw("OKSwitch | "+status,40,22);SDL_RenderPresent(r);
    stream=cctvChannelFocus?cctv.playback(cctvChannels[selected]):football.playback(footballMatches[selected]);
    if(!stream.succeeded){liveError=stream.error.message;status=liveName+" · "+liveError;}
    else{
        liveError.clear();
        auto showPlayerStatus=[&](const std::string& message){SDL_SetRenderDrawColor(r,8,13,22,255);SDL_RenderClear(r);uiText.draw(message,30,24,1220,true);SDL_RenderPresent(r);};
        while(true){
            media::PlaybackOptions options;options.measureText=[&](const std::string& value){return uiText.width(value);};options.openSettings=openSettings;
            options.liveQualityLabels={"当前线路固定画质"};options.displayTitle=liveName;
            if(cctvChannelFocus){
                options.currentLiveChannelId=cctvChannels[selected].id;
                options.toggleLiveFavorite=toggleLiveFavorite;
                for(const auto& channel:cctvChannels)options.liveChannels.push_back({channel.id,channel.name,channel.group,liveFavorite(channel.id)});
            }
            auto played=media::VideoPlayer::play(r,stream.value,options,showPlayerStatus,[&](const std::string& value,int x,int y,int width){uiText.draw(value,x,y,width,true);});
            if(played.requestedLiveChannelId.empty()){
                status=played.error.empty()?"已退出足球直播":played.error;break;
            }
            auto it=std::find_if(cctvChannels.begin(),cctvChannels.end(),[&](const auto& channel){return channel.id==played.requestedLiveChannelId;});
            if(it==cctvChannels.end())break;
            selected=(size_t)(it-cctvChannels.begin());liveName=it->name;
            showPlayerStatus("正在切换到 "+liveName+"...");
            stream=cctv.playback(*it);
            if(!stream.succeeded){liveError=stream.error.message;status=liveName+" · "+liveError;break;}
        }
        if(cctvChannelFocus){const std::string keep=cctvChannels[selected].id;sortLiveChannels();
            auto it=std::find_if(cctvChannels.begin(),cctvChannels.end(),[&](const auto& channel){return channel.id==keep;});
            if(it!=cctvChannels.end())selected=(size_t)(it-cctvChannels.begin());}
    }
}else if(!resourceLoading&&(k&HidNpadButton_A)&&view==View::Browse&&selected<browseItems.size()&&browseItems[selected].detailUrl=="okswitch:history"){
    rememberPage();view=View::History;selected=0;status="最近观看";
}else if(!resourceLoading&&(k&HidNpadButton_A)&&view==View::Browse&&selected<browseItems.size()&&browseItems[selected].detailUrl=="okswitch:favorites"){
    rememberPage();view=View::Favorites;selected=0;status="收藏";
}else if(historyOpenRequested&&view==View::History&&selected<historyCards().size()){
    pendingHistoryResume=*historyCards()[selected];openResource(pendingHistoryResume->item);
}else if((k&HidNpadButton_A)&&view==View::Favorites&&selected<favorites.size()){
    openResource(favorites[selected]);
}
else if((k&HidNpadButton_A)&&view==View::Browse&&categories[category].kind==9&&!youtubeLoading&&selected<browseItems.size()){
    const auto item=browseItems[selected];
    if(item.detailUrl.rfind("yt:channel:",0)==0){youtubeChannelId=item.detailUrl.substr(11);youtubeChannelName=item.title;youtubePage=YouTubePage::Channel;
        youtubeActiveNav=youtubeNavSelected=2;youtubeQueuedCards.clear();
        youtube.channelVideos(youtubeChannelId);youtubeLoading=true;browseItems.clear();selected=0;status="YouTube · 正在加载 "+youtubeChannelName;}
    else if(item.detailUrl.rfind("yt:video:",0)==0){youtubePendingItem=item;youtubePendingTitle=item.title;youtubeRecovery={};
        // Give the proxy to playback immediately, not after resolving the URL.
        posters.clear();youtube.playback(item.detailUrl.substr(9));youtubeLoading=true;youtubePlaying=true;status="YouTube · 正在获取播放地址...";}
}
else if((k&HidNpadButton_A)&&view==View::Browse&&categories[category].kind==10&&selected<browseItems.size())openResource(browseItems[selected]);
else if((k&HidNpadButton_A)&&view==View::Browse&&categories[category].kind!=9&&!browseItems.empty())runSearch(browseItems[selected].title);
else if((k&HidNpadButton_A)&&view==View::Search&&selected<visibleSearch.size()){
    openResource(searchItems[visibleSearch[selected]]);
}
else if(!lineLoading&&(k&HidNpadButton_A)&&view==View::Shares&&!detail.shares.empty()){
    autoTryingLines=false;openDetailLine(activeShare);
}
else if((k&HidNpadButton_A)&&view==View::Files&&activeCloud!=CloudKind::Guazi&&!cloudItems.empty()&&cloudItems[selected].type==cloud::EntryType::Directory){const std::string directory=activeCloud==CloudKind::Baidu?cloudItems[selected].shareToken:cloudItems[selected].id;auto l=activeCloud==CloudKind::Baidu?baidu.listFiles(session,directory):quark.listFiles(session,directory);if(l.succeeded){rememberPage();dirs.push_back(directory);cloudItems=l.value;sortCloudEntries(cloudItems);selected=0;status="Loaded "+std::to_string(cloudItems.size())+(activeCloud==CloudKind::Baidu?" Baidu items":" Quark items");}else status=l.error.message;}
else if(((k&HidNpadButton_A)||resumeLoginPlayback||autoPlayEpisode)&&view==View::Files&&selected<cloudItems.size()){
    autoPlayEpisode=false;
    const bool startEpisodeFromBeginning=playNextFromStart;
    playNextFromStart=false;
    const bool authenticated=activeCloud==CloudKind::Guazi?true:(activeCloud==CloudKind::Baidu?baiduLoginApplied:loginApplied);
    const bool baiduStatusInvalid=activeCloud==CloudKind::Baidu&&(
        status.find("登录状态无效")!=std::string::npos
        ||status.find("重新扫码")!=std::string::npos
        ||status.find("会话不完整")!=std::string::npos
        ||status.find("权限")!=std::string::npos);
    if(!authenticated||baiduStatusInvalid){rememberLoginPlayback();playerFullscreen=true;startCloudLogin(baiduStatusInvalid);status=activeCloud==CloudKind::Baidu?"请扫描新的百度网盘登录二维码":"请先扫码登录夸克";}
    else{
        auto showPlayerStatus=[&](const std::string& message){
            SDL_SetRenderDrawColor(r,8,13,22,255);SDL_RenderClear(r);
            uiText.draw(message,30,24,1220,true);SDL_RenderPresent(r);
        };
        const std::string requestedFileId=cloudItems[selected].id;
        bool sourceReady=!playbackSource.url.empty()&&playbackSourceFileId==requestedFileId&&playbackCloud==activeCloud;
        if(!sourceReady){
            if(!playbackSource.url.empty()){
                showPlayerStatus("正在清理上一集的临时转存文件...");
                std::string ignored;cleanupPlayback(ignored);
                playbackSource={};playbackSourceFileId.clear();
            }
            status=activeCloud==CloudKind::Guazi?(detailItem.detailUrl.rfind("okswitch:huangguo:",0)==0?"正在获取短剧播放地址...":"正在解析秒播地址..."):(activeCloud==CloudKind::Baidu?"正在解析百度播放地址...":"正在转存并解析播放地址...");showPlayerStatus(status);
            cloud::ProviderResult<cloud::PlaybackSource> source;
            bool cancelled=false;
            if(activeCloud==CloudKind::Guazi){source=mediaSource.guaziPlayback(cloudItems[selected].playbackHint);}
            else if(!baiduPlaybackLoader.request(session,cloudItems[selected],activeCloud==CloudKind::Baidu))status="上一次播放解析正在结束，请稍后重试";
            else{
                const Uint32 resolveStarted=SDL_GetTicks();
                while(!baiduPlaybackLoader.poll(source)){
                    padUpdate(&pad);const u64 waitKeys=padGetButtonsDown(&pad);
                    if(waitKeys&HidNpadButton_B){baiduPlaybackLoader.cancel();cancelled=true;status="已取消播放地址解析";break;}
                    const std::string stage=activeCloud==CloudKind::Baidu?"正在解析百度播放地址":"正在转存并解析播放地址";
                    showPlayerStatus(stage+" · "+std::to_string((SDL_GetTicks()-resolveStarted)/1000)+" 秒 · B 取消");
                    SDL_Delay(16);
                }
            }
            if(!cancelled&&source.succeeded){playbackSource=std::move(source.value);playbackSourceFileId=requestedFileId;playbackCloud=activeCloud;sourceReady=true;}
            else if(!cancelled&&!source.error.message.empty()){
                status=source.error.message;
                const bool baiduCredentialFailure=activeCloud==CloudKind::Baidu&&(
                    source.error.code==cloud::ProviderErrorCode::AuthenticationRequired
                    ||source.error.message.find("登录状态")!=std::string::npos
                    ||source.error.message.find("重新扫码")!=std::string::npos
                    ||source.error.message.find("会话不完整")!=std::string::npos
                    ||source.error.message.find("权限")!=std::string::npos);
                if(baiduCredentialFailure&&!resumeLoginPlayback){
                    rememberLoginPlayback();playerFullscreen=true;startCloudLogin(true);
                    status="百度登录或权限已失效，请扫描新的登录二维码";
                }
            }
            else if(!cancelled&&status.rfind("上一次",0)!=0)status="播放地址解析失败";
        }
        if(sourceReady){
            playerFullscreen=false;
            const bool shortDrama=detailItem.detailUrl.rfind("okswitch:huangguo:",0)==0;
            if(shortDrama)posters.clear();
            playbackSource.parallelFetches=shortDrama?2:(appletMode?1:(dockedMode?3:2));
            media::PlaybackOptions playOptions;playOptions.measureText=[&](const std::string& value){return uiText.width(value);};playOptions.openSettings=openSettings;size_t episodeOrdinal=0;for(size_t i=0;i<=selected&&i<cloudItems.size();++i)if(cloudItems[i].type==cloud::EntryType::File)++episodeOrdinal;playOptions.displayTitle=detailItem.title+" · "+episodeLabel(cloudItems[selected].name,episodeOrdinal);playOptions.canPrevious=std::any_of(cloudItems.begin(),cloudItems.begin()+selected,[](const auto& item){return item.type==cloud::EntryType::File;});playOptions.canNext=std::any_of(cloudItems.begin()+std::min(selected+1,cloudItems.size()),cloudItems.end(),[](const auto& item){return item.type==cloud::EntryType::File;});
            const std::string shareUrl=activeShare<detail.shares.size()?detail.shares[activeShare].url:"";
            if(!shortDrama){
                if(const auto* preferences=playbackHistory.findPreferences(detailItem.title,detailItem.detailUrl)){playOptions.introSkipSeconds=preferences->introSkipSeconds;playOptions.outroSkipSeconds=preferences->outroSkipSeconds;playOptions.volumePercent=preferences->volumePercent;}
                else if(const auto* series=playbackHistory.findSeries(detailItem.detailUrl)){playOptions.introSkipSeconds=series->introSkipSeconds;playOptions.outroSkipSeconds=series->outroSkipSeconds;playOptions.volumePercent=series->volumePercent;}
            }
            const int episodeNumber=episodeNumberFromName(cloudItems[selected].name);
            if(!shortDrama&&!startEpisodeFromBeginning){
                if(const auto* prior=playbackHistory.find(detailItem.detailUrl,shareUrl,cloudItems[selected].id))playOptions.resumeSeconds=prior->positionSeconds;
                else if(const auto* prior=playbackHistory.findTitleEpisode(detailItem.title,episodeNumber,(int)episodeOrdinal))playOptions.resumeSeconds=prior->positionSeconds;
                if(pendingHistoryResume){if(auto index=resumeEpisodeIndex(*pendingHistoryResume);index&&*index==selected)playOptions.resumeSeconds=pendingHistoryResume->positionSeconds;}
            }
            media::PlaybackRecord record;
            auto saveProgress=[&](const media::PlaybackResult& snapshot){
                record.positionSeconds=snapshot.positionSeconds;record.durationSeconds=snapshot.durationSeconds;
                record.introSkipSeconds=snapshot.introSkipSeconds;record.outroSkipSeconds=snapshot.outroSkipSeconds;
                record.volumePercent=snapshot.volumePercent;record.updatedAt=std::time(nullptr);
                return playbackHistory.recordProgress(record);
            };
            if(!shortDrama){
                record.item=detailItem;
                if(!detail.posterUrl.empty())record.item.posterUrl=detail.posterUrl;
                record.shareUrl=shareUrl;
                record.fileId=cloudItems[selected].id;record.fileName=cloudItems[selected].name;
                record.episodeNumber=episodeNumber;record.episodeOrdinal=(int)episodeOrdinal;
                playOptions.onProgress=saveProgress;
            }
            bool preferencesWriteFailed=false;
            if(!shortDrama)playOptions.onPreferencesChanged=[&](int intro,int outro,int volume){media::SeriesPlaybackPreferences preferences;preferences.title=detailItem.title;preferences.detailUrl=detailItem.detailUrl;preferences.introSkipSeconds=intro;preferences.outroSkipSeconds=outro;preferences.volumePercent=volume;preferences.updatedAt=std::time(nullptr);if(!playbackHistory.recordPreferences(preferences))preferencesWriteFailed=true;};
            auto played=media::VideoPlayer::play(r,playbackSource,playOptions,showPlayerStatus,
                [&](const std::string& value,int x,int y,int width){uiText.draw(value,x,y,width,true);});
            bool playbackPreferencesSaved=!preferencesWriteFailed;
            if(played.opened&&!shortDrama){pendingHistoryResume.reset();media::SeriesPlaybackPreferences preferences;preferences.title=detailItem.title;preferences.detailUrl=detailItem.detailUrl;preferences.introSkipSeconds=played.introSkipSeconds;preferences.outroSkipSeconds=played.outroSkipSeconds;preferences.volumePercent=played.volumePercent;preferences.updatedAt=std::time(nullptr);playbackPreferencesSaved=playbackHistory.recordPreferences(preferences)&&playbackPreferencesSaved;}
            const bool progressSaved=shortDrama||!played.presented||played.positionSeconds<=0||saveProgress(played);
            if(!played.error.empty())status=played.error;
            else status=played.completed?"播放完成":"已退出播放";
            if(played.completed||!played.error.empty()||played.episodeDelta!=0){
                showPlayerStatus("正在清理本次临时转存文件...");
                std::string cleanupError;bool cleaned=cleanupPlayback(cleanupError);
                playbackSource={};playbackSourceFileId.clear();
                // When opening the stream already failed, keep that useful
                // playback error visible. Cleanup is best effort in this path.
                if(!cleaned&&played.error.empty())status+=" · 临时文件清理失败："+cleanupError;
            }else status+="，再次打开本集可直接继续";
            const int episodeDelta=played.episodeDelta!=0?played.episodeDelta:(autoPlayNext&&played.completed&&played.error.empty()?1:0);
            if(episodeDelta!=0){long long next=(long long)selected;do{next+=episodeDelta;}while(next>=0&&next<(long long)cloudItems.size()&&cloudItems[(size_t)next].type!=cloud::EntryType::File);if(next>=0&&next<(long long)cloudItems.size()){selected=(size_t)next;autoPlayEpisode=true;playNextFromStart=true;status=episodeDelta<0?"正在播放上一集...":"正在播放下一集...";}else if(played.completed&&autoPlayNext&&episodeDelta>0){status="播放完成 · 已经是最后一集";lastEpisodeNoticeUntil=SDL_GetTicks()+2500;}}
            if(!playbackPreferencesSaved)status+=" · 剧集设置保存失败，请检查 SD 卡";
            if(!progressSaved)status+=" · 进度保存失败，请检查 SD 卡";
        }
    }
}
if((k&HidNpadButton_B)&&view==View::Browse&&categories[category].kind==8&&footballMatchFocus){
    if(miguClipFocus){miguClipFocus=false;selected=miguMatchSelected;status="咪咕中超 · 选择比赛查看录播和集锦";}
    else if(miguScheduleFocus){miguScheduleLoader.cancel();miguScheduleFocus=false;miguMatches=miguOverview;selected=miguMatches.size();status="咪咕中超 · 近期赛程";}
    else{miguScheduleLoader.cancel();footballMatchFocus=false;miguMatchFocus=false;miguLiveFocus=false;cctvChannelFocus=false;liveError.clear();selected=footballSourceSelected;status="足球赛事 · 选择线路后按 A 加载";}
    k=0;
}
if(lineLoading&&(k&HidNpadButton_B)){cloudLineLoader.cancel();lineLoading=false;autoOpenFirstShare=false;autoTryingLines=false;status="已取消线路加载";k=0;}
if((k&HidNpadButton_B)&&view==View::Browse&&categories[category].kind==9){
    if(youtubeLoading){youtube.cancel();youtubeLoading=false;youtubePlaying=false;youtubeHomeWaitingForProxy=false;status="YouTube · 已取消加载";}
    else if(youtubePage==YouTubePage::History){youtubeNavSelected=1;youtubePage=YouTubePage::Explore;requestYoutubeHome();browseItems.clear();selected=0;}
    else if(youtubePage==YouTubePage::Channel){youtubePage=YouTubePage::Subscriptions;youtube.subscriptions();youtubeLoading=true;browseItems.clear();selected=0;status="YouTube · 正在返回订阅频道...";}
    else if(youtubePage==YouTubePage::Subscriptions){youtubeNavSelected=1;youtubePage=YouTubePage::Explore;requestYoutubeHome();browseItems.clear();selected=0;}
    k=0;
}
if(k&HidNpadButton_B){autoOpenFirstShare=false;autoTryingLines=false;if(view==View::SearchHome)youtubeSearchMode=false;if(view==View::Search&&searchPending){searchLoader.cancel();searchPending=false;}backPage();}
if(autoOpenFirstShare&&view==View::Shares&&SDL_TICKS_PASSED(SDL_GetTicks(),autoOpenShareAt)){
    if(autoTryLine<detail.shares.size())openDetailLine(autoTryLine);
    else{autoOpenFirstShare=false;autoTryingLines=false;status="所有 "+std::to_string(detail.shares.size())+" 条网盘线路均已失效或不可用";}
}
refreshSearchIndex(); // Back may have restored a different result set this frame.
if(view!=View::Browse || categories[category].kind!=9){
    SDL_SetRenderDrawColor(r,18,24,38,255);SDL_RenderClear(r);
    std::string posterError=(view==View::Browse&&selected<browseItems.size()&&browseItems[selected].detailUrl!="okswitch:history")
        ?posters.error(browseItems[selected].posterUrl):"";
    uiText.draw("OKSwitch | "+status+(posterError.empty()?"":" | Poster: "+posterError),40,22);
}
size_t first=selected>9?selected-9:0;
if(view==View::Browse&&categories[category].kind==9){
    const std::string imageProxy=youtube.currentProxy();
    static std::string previousImageProxy;
    if(imageProxy!=previousImageProxy){posters.clear();previousImageProxy=imageProxy;}
    static std::string scrollingTitle;
    static Uint64 titleSelectedAt=0;
    const std::string currentTitle=selected<browseItems.size()?browseItems[selected].title:"";
    if(currentTitle!=scrollingTitle){scrollingTitle=currentTitle;titleSelectedAt=SDL_GetTicks64();}
    SDL_SetRenderDrawColor(r,10,10,12,255);SDL_RenderClear(r);
    SDL_Rect rail{0,0,238,720};SDL_SetRenderDrawColor(r,25,25,28,255);SDL_RenderFillRect(r,&rail);
    if(youtubeLogo){SDL_Rect brand{28,36,179,40};SDL_RenderCopy(r,youtubeLogo,nullptr,&brand);}
    const char* navigation[]={"搜索","首页","订阅频道","热门视频","观看历史","设置"};
    for(int n=0;n<6;++n){
        const int y=145+n*62;
        if((youtubeNavFocus?youtubeNavSelected:youtubeActiveNav)==n){SDL_Rect active{16,y-12,206,53};SDL_SetRenderDrawColor(r,youtubeNavFocus?175:55,youtubeNavFocus?35:55,youtubeNavFocus?35:60,255);SDL_RenderFillRect(r,&active);}
        uiText.draw(navigation[n],28,y,192,false);
    }
    posters.beginFrame(youtubePlaying?0:7);
    const auto accountAvatar=youtube.signedIn()?youtube.profileImage():std::string();
    const size_t start=(selected/6)*6;
    static std::string previousFirst;
    const auto firstId=start<browseItems.size()?browseItems[start].detailUrl:std::string();
    if(!youtubePlaying&&firstId!=previousFirst){
        std::vector<std::string> visible{accountAvatar};
        for(size_t i=start;i<std::min(start+6,browseItems.size());++i)
            visible.push_back(browseItems[i].posterUrl);
        posters.retainRequestsForPage(visible);
        previousFirst=firstId;
    }
    auto* avatar=accountAvatar.empty()?nullptr:posters.get(accountAvatar,imageProxy);
    if(avatar){
        constexpr int segments=64;constexpr float pi=3.14159265358979323846f;
        SDL_Vertex circle[1+segments*2];int triangles[segments*9];
        const float cx=1240.0f,cy=55.0f,radius=22.0f;
        circle[0]={{cx,cy},{255,255,255,255},{0.5f,0.5f}};
        for(int i=0;i<segments;++i){
            const float angle=2.0f*pi*i/segments;
            const float dx=std::cos(angle),dy=std::sin(angle);
            circle[1+i]={{cx+(radius-1)*dx,cy+(radius-1)*dy},{255,255,255,255},{0.5f+0.5f*dx*(radius-1)/radius,0.5f+0.5f*dy*(radius-1)/radius}};
            circle[1+segments+i]={{cx+(radius+1)*dx,cy+(radius+1)*dy},{255,255,255,0},{0.5f+0.5f*dx,0.5f+0.5f*dy}};
            const int next=(i+1)%segments;
            triangles[i*9]=0;triangles[i*9+1]=1+i;triangles[i*9+2]=1+next;
            triangles[i*9+3]=1+i;triangles[i*9+4]=1+segments+i;triangles[i*9+5]=1+segments+next;
            triangles[i*9+6]=1+i;triangles[i*9+7]=1+segments+next;triangles[i*9+8]=1+next;
        }
        SDL_SetTextureScaleMode(avatar,SDL_ScaleModeLinear);
        SDL_RenderGeometry(r,avatar,circle,1+segments*2,triangles,segments*9);
    }
    const std::string heading=youtubePage==YouTubePage::Channel?youtubeChannelName:youtubePage==YouTubePage::Subscriptions?"订阅频道":youtubePage==YouTubePage::History?(youtubeAccountHistory?"账号观看历史":"本机观看历史"):youtubeActiveNav==0?"搜索结果":youtubeActiveNav==3?"热门视频":youtubeSubscriptionHome?"订阅频道":youtubeAccountHome?"账号推荐":youtube.signedIn()?"账号推荐":"发现视频";
    uiText.draw(heading,270,42,680,true);
    uiText.draw("L/R 切页 · − 设置",950,42,255,true);
    std::string youtubeDisplayStatus=status;
    if(youtube.signedIn()&&!avatar){
        const auto avatarError=accountAvatar.empty()?youtube.profileStatus():posters.error(accountAvatar);
        if(!avatarError.empty())youtubeDisplayStatus+=" · 头像："+avatarError;
    }
    if(youtubePage==YouTubePage::History&&!youtubeHistory.readable())
        youtubeDisplayStatus+=" · 本机历史无法读取，已保留原文件";
    if(uiText.prefix(youtubeDisplayStatus,975)<youtubeDisplayStatus.size())
        uiText.drawLines(youtubeDisplayStatus,270,72,975,2,24);
    else uiText.draw(youtubeDisplayStatus,270,83,975,true);
    for(size_t i=start;i<std::min(start+6,browseItems.size());++i){
        const int slot=(int)(i-start),x=270+(slot%3)*325,y=125+(slot/3)*272;
        const bool focused=i==selected&&!youtubeNavFocus;
        SDL_Rect card{x,y,305,259};SDL_SetRenderDrawColor(r,focused?65:24,focused?65:24,focused?70:27,255);SDL_RenderFillRect(r,&card);
        if(focused){SDL_SetRenderDrawColor(r,235,235,240,255);SDL_RenderDrawRect(r,&card);}
        SDL_Rect cover{x+3,y+3,299,168};
        SDL_SetRenderDrawColor(r,15,15,18,255);SDL_RenderFillRect(r,&cover);
        if(auto* poster=posters.get(browseItems[i].posterUrl,imageProxy)){
            SDL_SetTextureScaleMode(poster,SDL_ScaleModeLinear);int w=0,h=0;SDL_QueryTexture(poster,nullptr,nullptr,&w,&h);
            SDL_Rect dst=cover;
            if(browseItems[i].detailUrl.rfind("yt:channel:",0)==0){dst.w=128;dst.h=128;dst.x+=(cover.w-dst.w)/2;dst.y+=(cover.h-dst.h)/2;}
            else if(w>0&&h>0){const float scale=std::min((float)cover.w/w,(float)cover.h/h);dst.w=(int)(w*scale);dst.h=(int)(h*scale);dst.x+=(cover.w-dst.w)/2;dst.y+=(cover.h-dst.h)/2;}
            SDL_RenderCopy(r,poster,nullptr,&dst);
        }
        if(!browseItems[i].duration.empty()&&browseItems[i].detailUrl.rfind("yt:video:",0)==0){
            const auto& duration=browseItems[i].duration;
            const int width=std::min(110,uiText.width(duration)+14);
            SDL_Rect badge{cover.x+cover.w-width-7,cover.y+cover.h-35,width,29};
            SDL_SetRenderDrawBlendMode(r,SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(r,0,0,0,210);SDL_RenderFillRect(r,&badge);
            uiText.draw(duration,badge.x+7,badge.y+2,width-12,true);
        }
        const auto& title=browseItems[i].title;
        const auto split=uiText.prefix(title,285);
        uiText.draw(title.substr(0,split),x+10,y+179,285,false);
        const std::string remainder=title.substr(split);const int titleWidth=uiText.width(remainder);int offset=0;
        if(focused&&titleWidth>285){const Uint64 elapsed=SDL_GetTicks64()-titleSelectedAt;const Uint64 travel=(Uint64)(titleWidth-285)*1000/35;const Uint64 phase=elapsed%(travel+2800);if(phase>1400)offset=(int)std::min<Uint64>(titleWidth-285,(phase-1400)*35/1000);}
        SDL_Rect titleClip{x+10,y+205,285,TTF_FontHeight(f)};SDL_RenderSetClipRect(r,&titleClip);
        uiText.draw(remainder,x+10-offset,y+205,std::max(285,titleWidth),false);SDL_RenderSetClipRect(r,nullptr);
        SDL_Rect channelClip{x+10,y+233,285,TTF_FontHeight(f)};SDL_RenderSetClipRect(r,&channelClip);
        uiText.draw(browseItems[i].sourceName,x+10,y+233,std::max(285,uiText.width(browseItems[i].sourceName)),false);SDL_RenderSetClipRect(r,nullptr);
    }
    if(!youtubePlaying&&!youtubeLoading&&!youtubeNavFocus&&youtubeActiveNav==1
        &&youtubePage==YouTubePage::Explore&&SDL_GetTicks64()-titleSelectedAt>=450){
        // Exactly one adjacent page. Visible images always enter the queue first.
        const size_t next=start+6;
        for(size_t i=0;i<6;++i){
            const size_t index=next+i;
            if(index<browseItems.size())posters.prefetch(browseItems[index].posterUrl,imageProxy);
            else if(index-browseItems.size()<youtubeQueuedCards.size())
                posters.prefetch(youtubeQueuedCards[index-browseItems.size()].posterUrl,imageProxy);
        }
    }
    if(youtubeLoading)uiText.draw("正在加载 · B 取消",620,685,500,true);
    else if(browseItems.empty())uiText.draw("暂无内容 · Y 搜索 · 左键打开导航",365,350,750,true);
    else uiText.draw(std::to_string(selected+1)+" / "+std::to_string(browseItems.size())+"   A 打开 · Y 搜索 · X 订阅 · ZR 刷新",270,685,975,true);
}else if(view==View::Browse){std::string tabs="L/R  ["+std::string(categories[category].name)+"]";if(categories[category].kind==4||categories[category].kind==5)tabs+="  X Sort: "+std::string(sortNames[sortIndex]);if(categories[category].kind==10)tabs+="  X 分类: "+std::string(dramaSectionNames[dramaSection]);uiText.draw(tabs+(((categories[category].kind>0&&categories[category].kind<6)||(categories[category].kind==10&&dramaSection!=0))?"  Page "+std::to_string(page):""),40,62);if(categories[category].kind==8){
    if(miguScheduleFocus&&miguMatchFocus&&!miguClipFocus){
        posters.beginFrame(2);
        uiText.draw("咪咕中超 · "+(miguTeamId.empty()?std::string("全部赛程"):miguTeamName),40,108,550,true);
        const std::string scheduleHelp="上下滚动 · Y 球队 · A 打开 · X 登录 · B 返回";
        const int helpWidth=std::min(680,uiText.width(scheduleHelp));uiText.draw(scheduleHelp,1235-helpWidth,108,helpWidth,true);
        const size_t start=selected>4?std::min(selected-4,miguMatches.size()>9?miguMatches.size()-9:0):0;
        for(size_t i=start;i<std::min(start+9,miguMatches.size());++i){
            const auto& match=miguMatches[i];SDL_Rect row{35,148+(int)(i-start)*52,1200,46};
            SDL_SetRenderDrawColor(r,i==selected?55:28,i==selected?150:46,i==selected?125:68,255);SDL_RenderFillRect(r,&row);
            const int teamY=row.y+(row.h-TTF_FontHeight(f))/2;
            uiText.draw(match.date,row.x+12,teamY,180,true);
            // Equal slots around the centre: name / badge / score / badge / name.
            const int centre=row.x+585;
            const int homeRight=centre-80,awayLeft=centre+80;
            uiText.draw(match.home,homeRight-std::min(280,uiText.width(match.home)),teamY,280,true);
            uiText.draw(match.score,centre-uiText.width(match.score)/2,teamY,80,true);
            uiText.draw(match.away,awayLeft,teamY,280,true);
            auto badge=[&](const std::string& url,int x){if(url.empty())return;if(auto* logo=posters.get(url)){SDL_SetTextureScaleMode(logo,SDL_ScaleModeLinear);int w=0,h=0;SDL_QueryTexture(logo,nullptr,nullptr,&w,&h);if(w>0&&h>0){const float scale=36.0f/std::max(w,h);SDL_Rect dst{x+(36-(int)(w*scale))/2,row.y+(row.h-(int)(h*scale))/2,(int)(w*scale),(int)(h*scale)};SDL_RenderCopy(r,logo,nullptr,&dst);}}};
            badge(match.homeLogo,centre-68);badge(match.awayLogo,centre+32);
            uiText.draw(match.status==2?"集锦／回放":match.status==1?"直播中":"未开赛",row.x+990,teamY,195,true);
        }
        if(miguMatches.empty())uiText.draw("当前日期范围没有该球队比赛，上／下加载更多，Y 更换球队",55,190,1150,true);
        uiText.draw(std::to_string(miguMatches.empty()?0:selected+1)+" / "+std::to_string(miguMatches.size())+
            (miguScheduleLoader.busy()?" · 加载赛程中…":" · 滚动到边缘加载相邻日期"),40,628,1150,true);
    }else{
    uiText.draw("体育线路",40,112,330,true);uiText.draw(footballMatchFocus?(cctvChannelFocus?"电视频道 · A 播放":(miguLiveFocus?"咪咕精选足球 · A 播放 · X 扫码登录":(miguMatchFocus?(miguClipFocus?"咪咕视频 · A 播放 · X 扫码登录":"咪咕中超 · A 打开比赛 · X 登录"):"飞球赛事 · A 播放"))):"足球赛事与体育频道直播",410,112,800,true);
    for(size_t i=0;i<footballSources.size();++i){const size_t activeSource=footballMatchFocus?footballSourceSelected:selected;SDL_Rect row{35,155+(int)i*72,315,56};SDL_SetRenderDrawColor(r,i==activeSource?55:28,i==activeSource?180:46,i==activeSource?150:68,255);SDL_RenderFillRect(r,&row);uiText.draw(sourceDisplayLabel(footballSources[i],true),row.x+20,row.y+18,row.w-40,true);}
    SDL_Rect panel{400,155,835,430};SDL_SetRenderDrawColor(r,23,34,50,255);SDL_RenderFillRect(r,&panel);
    if(!footballMatchFocus){uiText.draw("选择左侧线路并按 A 打开",445,220,730,true);uiText.draw("咪咕精选直播、中超回放与电视频道",445,290,730,true);}
    else if(cctvChannelFocus){
        const size_t first=selected>6?selected-6:0;
        for(size_t i=first;i<std::min(first+7,cctvChannels.size());++i){
            SDL_Rect row{420,170+(int)(i-first)*58,795,50};
            SDL_SetRenderDrawColor(r,i==selected?55:31,i==selected?150:49,i==selected?125:66,255);SDL_RenderFillRect(r,&row);
            uiText.draw(std::string(liveFavorite(cctvChannels[i].id)?"★ ":"")+cctvChannels[i].name,row.x+16,row.y+11,510,true);
            uiText.draw(cctvChannels[i].group,row.x+535,row.y+11,245,true);
        }
        uiText.draw(std::to_string(cctvChannels.empty()?0:selected+1)+" / "+std::to_string(cctvChannels.size())+" · 播放时按 A 选频道，X 收藏",420,596,790,true);
        if(!liveError.empty())uiText.draw(liveError,435,628,770,true);
    }
    else if(miguLiveFocus){
        if(miguLiveMatches.empty())uiText.draw("当前精选赛事没有直播或即将开始的足球比赛",435,220,770,true);
        const size_t matchFirst=selected>6?selected-6:0;
        for(size_t i=matchFirst;i<std::min(matchFirst+7,miguLiveMatches.size());++i){
            const auto& match=miguLiveMatches[i];SDL_Rect row{420,170+(int)(i-matchFirst)*57,795,49};
            SDL_SetRenderDrawColor(r,i==selected?55:31,i==selected?150:49,i==selected?125:66,255);SDL_RenderFillRect(r,&row);
            uiText.draw(std::string(match.live?"[直播] ":"[预约] ")+match.title,row.x+14,row.y+7,610,true);
            const std::string when=match.kickoffTime.size()>=12?match.kickoffTime.substr(4,2)+"/"+match.kickoffTime.substr(6,2)+" "+match.kickoffTime.substr(8,2)+":"+match.kickoffTime.substr(10,2):"";
            uiText.draw(when,row.x+625,row.y+7,155,true);
        }
        if(!liveError.empty())uiText.draw(liveError,435,590,770,true);
    }
    else if(miguMatchFocus){
        posters.beginFrame(2);
        if(miguClipFocus){
            if(miguClips.empty())uiText.draw("该场赛事暂无回放或集锦",445,220,730,true);
            const size_t clipFirst=selected>6?selected-6:0;for(size_t i=clipFirst;i<std::min(clipFirst+7,miguClips.size());++i){const auto& clip=miguClips[i];SDL_Rect row{420,170+(int)(i-clipFirst)*57,795,49};SDL_SetRenderDrawColor(r,i==selected?55:31,i==selected?150:49,i==selected?125:66,255);SDL_RenderFillRect(r,&row);uiText.draw(clip.title,row.x+14,row.y+7,630,true);uiText.draw(clip.duration,row.x+670,row.y+7,100,true);}
        }else{
            const size_t matchFirst=selected>6?selected-6:0;
            for(size_t i=matchFirst;i<std::min(matchFirst+7,miguMatches.size()+1);++i){
                SDL_Rect row{420,170+(int)(i-matchFirst)*57,795,49};SDL_SetRenderDrawColor(r,i==selected?55:31,i==selected?150:49,i==selected?125:66,255);SDL_RenderFillRect(r,&row);
                if(i==miguMatches.size()){uiText.draw(miguScheduleLoader.busy()?"正在加载赛程…":"全部赛程  >",row.x+14,row.y+13,760,true);continue;}
                const auto& match=miguMatches[i];
                uiText.draw(match.date,row.x+14,row.y+5,160,true);
                const int centre=row.x+480;
                const int teamY=row.y+(row.h-TTF_FontHeight(f))/2;
                uiText.draw(match.home,centre-80-std::min(210,uiText.width(match.home)),teamY,210,true);
                uiText.draw(match.score,centre-uiText.width(match.score)/2,teamY,65,true);
                uiText.draw(match.away,centre+80,teamY,210,true);
                auto badge=[&](const std::string& url,int x){if(url.empty())return;if(auto* logo=posters.get(url)){SDL_SetTextureScaleMode(logo,SDL_ScaleModeLinear);int w=0,h=0;SDL_QueryTexture(logo,nullptr,nullptr,&w,&h);if(w>0&&h>0){float scale=36.0f/std::max(w,h);SDL_Rect dst{x+(36-(int)(w*scale))/2,row.y+(row.h-(int)(h*scale))/2,(int)(w*scale),(int)(h*scale)};SDL_RenderCopy(r,logo,nullptr,&dst);}}};
                badge(match.homeLogo,centre-68);badge(match.awayLogo,centre+32);
                uiText.draw((match.status==2?"集锦／回放  ":match.status==1?"直播中  ":"未开赛")+(match.status==0?std::string():match.score),row.x+14,row.y+28,760,true);
            }
        }
        if(!liveError.empty())uiText.draw(liveError,435,590,770,true);
    }
    else if(footballMatches.empty())uiText.draw("当前没有可用足球赛事",445,220,730,true);
    else{const size_t matchFirst=selected>6?selected-6:0;for(size_t i=matchFirst;i<std::min(matchFirst+7,footballMatches.size());++i){const auto& match=footballMatches[i];SDL_Rect row{420,170+(int)(i-matchFirst)*57,795,49};SDL_SetRenderDrawColor(r,i==selected?55:31,i==selected?150:49,i==selected?125:66,255);SDL_RenderFillRect(r,&row);const std::string prefix=match.liveStatus?"[直播] ":(match.time.empty()?"":match.time+"  ");uiText.draw(prefix+match.home+" VS "+match.away,row.x+14,row.y+7,610,true);uiText.draw(match.league,row.x+635,row.y+7,140,true);}}}}else{posters.beginFrame(categories[category].kind==10?6:2);first=(selected/12)*12;for(size_t i=first;i<std::min(first+12,browseItems.size());++i){int slot=(int)(i-first),col=slot%6,row=slot/6,x=35+col*205,y=105+row*265;SDL_Rect card{x,y,180,245};SDL_SetRenderDrawColor(r,i==selected?55:28,i==selected?180:46,i==selected?150:68,255);SDL_RenderFillRect(r,&card);SDL_Texture*p=posters.get(browseItems[i].posterUrl,browseItems[i].sourceName=="黄果短剧"&&media::huangguo::usingProxy()?youtube.currentProxy():std::string{});SDL_Rect cover{x+4,y+4,172,190};if(browseItems[i].detailUrl=="okswitch:history"){uiText.draw("最近观看",x+35,y+85,130,true);uiText.draw(std::to_string(historyCards().size())+" 部剧集",x+40,y+115,120,true);}else if(browseItems[i].detailUrl=="okswitch:favorites"){uiText.draw("收藏",x+55,y+80,120,true);uiText.draw(std::to_string(favorites.size())+" 部剧集",x+40,y+120,130,true);}else if(p)SDL_RenderCopy(r,p,nullptr,&cover);else{SDL_SetRenderDrawColor(r,45,57,76,255);SDL_RenderFillRect(r,&cover);}uiText.draw(browseItems[i].title,x+6,y+198,168,true);if(category==0&&isFavorite(browseItems[i].detailUrl)){SDL_Rect badge{x+4,y+4,62,24};SDL_SetRenderDrawColor(r,26,100,80,255);SDL_RenderFillRect(r,&badge);uiText.draw("收藏",x+10,y+6,50);}char meta[40]{};if(browseItems[i].rating>0)std::snprintf(meta,sizeof(meta),"评分 %.1f",browseItems[i].rating);if(meta[0])uiText.draw(meta,x+6,y+221,168);}}}
else if(view==View::SearchHome){
    uiText.draw(youtubeSearchMode?"搜索 YouTube 视频 · ZR 可输入中文":"搜索影片与资源",30,62,730);SDL_Rect input{30,94,735,55};SDL_SetRenderDrawColor(r,31,63,82,255);SDL_RenderFillRect(r,&input);uiText.draw(searchInput.empty()?"输入拼音或英文…":searchInput,50,111,690,true);
    const std::string rows[]={"1234567890","QWERTYUIOP","ASDFGHJKL","ZXCVBNM"};const int lengths[]={10,10,9,7};
    for(int row=0;row<4;++row)for(int col=0;col<lengths[row];++col){const int indent=row==2?28:(row==3?82:0);SDL_Rect key{30+indent+col*70,175+row*72,60,54};const bool focus=!suggestionFocus&&keyboardRow==row&&keyboardCol==col;SDL_SetRenderDrawColor(r,focus?55:35,focus?180:74,focus?150:94,255);SDL_RenderFillRect(r,&key);uiText.draw(std::string(1,rows[row][col]),key.x+21,key.y+16,30,true);}
    const std::string actions[]={"退格","清空","搜索"};const int widths[]={160,160,270};int actionX=52;for(int col=0;col<3;++col){SDL_Rect key{actionX,475,widths[col],58};const bool focus=!suggestionFocus&&keyboardRow==4&&keyboardCol==col;SDL_SetRenderDrawColor(r,focus?55:35,focus?180:74,focus?150:94,255);SDL_RenderFillRect(r,&key);uiText.draw(actions[col],key.x+20,key.y+18,key.w-40,true);actionX+=widths[col]+22;}
    SDL_SetRenderDrawColor(r,42,52,68,255);SDL_Rect divider{790,75,2,550};SDL_RenderFillRect(r,&divider);uiText.draw(searchInput.empty()?"历史与热门":"可能的名称",825,76,390,true);
    if(suggestionLoading)uiText.draw("正在联想…",825,125,390,true);else if(searchSuggestions.empty())uiText.draw(searchInput.empty()?"暂无候选":"继续输入或直接搜索",825,125,390,true);
    for(size_t i=0;i<searchSuggestions.size();++i){SDL_Rect item{815,112+(int)i*49,425,41};const bool focus=suggestionFocus&&i==suggestionSelected;SDL_SetRenderDrawColor(r,focus?55:28,focus?180:53,focus?150:72,255);SDL_RenderFillRect(r,&item);uiText.draw(searchSuggestions[i],item.x+15,item.y+11,item.w-30,true);}
}
else if(view==View::Search){
    // Start visible covers while providers are still returning results. Four
    // bounded workers keep the grid responsive without decoding on the UI thread.
    posters.beginFrame(10);
    constexpr int visibleSourceRows=9;
    const int sourceRows=static_cast<int>(sourceOrder.size())+1;
    int selectedSourceRow=0;
    if(sourceFilter>=0){
        const auto found=std::find(sourceOrder.begin(),sourceOrder.end(),static_cast<size_t>(sourceFilter));
        if(found!=sourceOrder.end())selectedSourceRow=static_cast<int>(found-sourceOrder.begin())+1;
    }
    const int maxSourceFirst=std::max(0,sourceRows-visibleSourceRows);
    int sourceFirst=std::max(0,selectedSourceRow-visibleSourceRows+1);
    sourceFirst=std::min(sourceFirst,maxSourceFirst);
    const int sourceLast=std::min(sourceRows,sourceFirst+visibleSourceRows);
    auto sourceLogo=[&](const std::string& name)->SDL_Texture*{
        if(name.find("💓")!=std::string::npos)return heartEmoji;
        if(name.find("💥")!=std::string::npos)return boomEmoji;
        if(name.find("🎇")!=std::string::npos)return sparkleEmoji;
        if(name.find("🍉")!=std::string::npos)return melonEmoji;
        if(name.find("秒播")!=std::string::npos)return boomEmoji;
        if(name.find("4K")!=std::string::npos||name.find("剧透")!=std::string::npos)return heartEmoji;
        return nullptr;
    };
    uiText.draw("选择来源  L / R  · "+std::string(sourceConfigOnline?"在线配置 ":"内置配置 ")+std::to_string(sourceOrder.size())+(configuredSiteCount?" / "+std::to_string(configuredSiteCount):"")+" · 显示 "+std::to_string(sourceFirst+1)+"-"+std::to_string(sourceLast)+" / "+std::to_string(sourceRows),30,70,900,true);
    for(int row=sourceFirst;row<sourceLast;++row){
        const int i=row?static_cast<int>(sourceOrder[row-1]):-1;
        SDL_Rect tab{25,110+(row-sourceFirst)*58,180,44};
        SDL_SetRenderDrawColor(r,i==sourceFilter?45:28,i==sourceFilter?150:46,i==sourceFilter?120:68,255);SDL_RenderFillRect(r,&tab);
        SDL_Texture* logo=i<0?nullptr:sourceLogo(sources[i].name);
        std::string label=i<0?"全部来源":sourceDisplayLabel(sources[i].name);
        const int labelX=logo?tab.x+33:40;
        const int labelWidth=logo?112:150;
        if(logo){SDL_Rect left{tab.x+5,tab.y+9,25,25};SDL_RenderCopy(r,logo,nullptr,&left);}
        uiText.draw(label,labelX,tab.y+12,labelWidth,true);
        if(logo){SDL_Rect right{labelX+std::min(labelWidth,uiText.width(label))+4,tab.y+9,25,25};SDL_RenderCopy(r,logo,nullptr,&right);}
    }
    first=(selected/10)*10;
    for(size_t i=first;i<std::min(first+10,visibleSearch.size());++i){
        const auto& item=searchItems[visibleSearch[i]];
        int slot=(int)(i-first),x=230+(slot%5)*203,y=110+(slot/5)*257;
        SDL_Rect card{x,y,188,245};SDL_SetRenderDrawColor(r,i==selected?55:28,i==selected?180:46,i==selected?150:68,255);SDL_RenderFillRect(r,&card);
        SDL_Texture* image=posters.get(item.posterUrl,item.sourceName=="黄果短剧"&&media::huangguo::usingProxy()?youtube.currentProxy():std::string{});SDL_Rect cover{x+4,y+4,180,177};
        if(image)SDL_RenderCopy(r,image,nullptr,&cover);
        else{uiText.draw("海报加载中",x+18,y+90,152,true);}
        SDL_Rect badge{x+4,y+4,180,25};SDL_SetRenderDrawColor(r,26,65,62,255);SDL_RenderFillRect(r,&badge);
        SDL_Texture* logo=sourceLogo(item.sourceName);
        const std::string sourceLabel=sourceDisplayLabel(item.sourceName);
        const int labelX=x+(logo?32:9),labelWidth=logo?118:170;
        if(logo){SDL_Rect left{x+7,y+6,22,22};SDL_RenderCopy(r,logo,nullptr,&left);}
        uiText.draw(sourceLabel,labelX,y+6,labelWidth,true);
        if(logo){SDL_Rect right{labelX+std::min(labelWidth,uiText.width(sourceLabel))+4,y+6,22,22};SDL_RenderCopy(r,logo,nullptr,&right);}
        uiText.draw(item.title,x+6,y+186,176,true);
        uiText.draw(item.status,x+6,y+216,176,true);
    }
    if(visibleSearch.empty()){
        std::string reason=searchPending?"该来源正在搜索...":"该来源暂无搜索结果";
        if(sourceFilter>=0){
            const auto found=std::find_if(searchSourceStatus.begin(),searchSourceStatus.end(),[&](const auto& entry){return entry.first==sources[sourceFilter].name;});
            if(found!=searchSourceStatus.end())reason=found->second;
        }
        uiText.draw(reason,245,120,850,true);
    }
}
else if(view==View::History||view==View::Favorites){
    const bool watching=view==View::History;
    const auto recent=historyCards();
    const size_t total=watching?recent.size():favorites.size();
    uiText.draw(watching?"最近观看":"收藏",35,68,400,true);
    if(watching&&!historyReadable)uiText.draw("历史文件读取失败，原文件已保留",40,130);
    else if(!watching&&!favoritesReadable)uiText.draw("收藏文件读取失败，原文件已保留",40,130);
    else if(!total)uiText.draw(watching?"暂无播放历史":"暂无收藏，打开资源详情后按 X 收藏",40,135);
    else{
        posters.beginFrame(4);
        first=(selected/12)*12;
        for(size_t i=first;i<std::min(first+12,total);++i){
            const auto* record=watching?recent[i]:nullptr;
            const auto& item=watching?record->item:favorites[i];
            const int slot=(int)(i-first),x=35+(slot%6)*205,y=105+(slot/6)*265;
            SDL_Rect card{x,y,180,245};SDL_SetRenderDrawColor(r,i==selected?55:28,i==selected?180:46,i==selected?150:68,255);SDL_RenderFillRect(r,&card);
            SDL_Rect cover{x+4,y+4,172,190};
            if(auto* poster=posters.get(item.posterUrl,item.sourceName=="黄果短剧"&&media::huangguo::usingProxy()?youtube.currentProxy():std::string{}))SDL_RenderCopy(r,poster,nullptr,&cover);
            else{SDL_SetRenderDrawColor(r,45,57,76,255);SDL_RenderFillRect(r,&cover);uiText.draw("暂无海报",x+40,y+85,100,true);}
            uiText.draw(item.title,x+6,y+198,168,true);
            const std::string meta=watching?item.sourceName+" · "+episodeLabel(record->fileName,(size_t)std::max(0,record->episodeOrdinal)):item.sourceName;
            uiText.draw(meta,x+6,y+221,168,true);
        }
        uiText.draw(watching?"A 打开剧集 · 长按 A 删除这部剧的历史 · B 返回":"A 打开资源 · B 返回",40,615,1200,true);
    }
}
else{
    posters.beginFrame(2);
    if(lineLoading){SDL_SetRenderDrawColor(r,8,13,22,255);SDL_Rect loadingPanel{30,75,430,225};SDL_RenderFillRect(r,&loadingPanel);uiText.draw("正在切换并加载线路...",50,260,390,true);}
    else if(detailItem.detailUrl.rfind("okswitch:huangguo:",0)==0){
        SDL_SetRenderDrawColor(r,8,13,22,255);SDL_Rect coverPanel{30,75,430,225};SDL_RenderFillRect(r,&coverPanel);
        if(auto* cover=posters.get(detail.posterUrl,detailItem.detailUrl.rfind("okswitch:huangguo:",0)==0&&media::huangguo::usingProxy()?youtube.currentProxy():std::string{})){SDL_Rect destination{150,84,172,190};SDL_RenderCopy(r,cover,nullptr,&destination);}
        else uiText.draw("黄果短剧 · 剧集列表",95,170,320,true);
    }else drawLogin({30,75,430,225},false);
    uiText.draw(detail.title.empty()?"夸克分享":detail.title,485,80,740,true);
    for(size_t i=0;i<detailFields.size();++i){
        const auto& field=detailFields[i];
        uiText.draw(field.text,485,field.y,field.overflow?645:740,false);
        if(field.overflow){SDL_SetRenderDrawColor(r,detailAction==3+(int)i?55:28,detailAction==3+(int)i?180:65,detailAction==3+(int)i?150:80,255);SDL_RenderFillRect(r,&field.button);uiText.draw("展开",field.button.x+18,field.button.y+4,55,false);}
    }
    // Wrap the synopsis on UTF-8 character boundaries.
    std::string line;size_t pos=0;
    for(int row=0;row<1&&pos<detail.description.size();++row){
        line.clear();for(int n=0;n<36&&pos<detail.description.size();++n){
            unsigned char c=detail.description[pos];size_t len=c<128?1:(c<224?2:(c<240?3:4));
            len=std::min(len,detail.description.size()-pos);line+=detail.description.substr(pos,len);pos+=len;
        }
        uiText.draw("简介："+line,485,232+row*27,740,false);
    }
    for(int action=0;action<2;++action){
        SDL_Rect button{485+action*220,270,205,34};
        SDL_SetRenderDrawColor(r,detailAction==action?55:28,detailAction==action?180:65,detailAction==action?150:80,255);SDL_RenderFillRect(r,&button);
        uiText.draw(action==0?"Summary / 简介  Y":(isFavorite(detailItem.detailUrl)?"已收藏 / 取消  X":"收藏  X"),button.x+10,button.y+7,185,true);
    }
    size_t lineFirst=(activeShare/5)*5;
    for(size_t i=lineFirst;i<std::min(lineFirst+5,detail.shares.size());++i){
        int x=30+(int)(i-lineFirst)*244;SDL_Rect tab{x,320,230,40};
        SDL_SetRenderDrawColor(r,i==activeShare?45:28,i==activeShare?150:46,i==activeShare?120:68,255);SDL_RenderFillRect(r,&tab);
        uiText.draw(detail.shares[i].label,x+12,330,206,true);
    }
    uiText.draw(detailItem.detailUrl.rfind("okswitch:huangguo:",0)==0?
        "上下选择剧集 · A 播放 · B 返回":"L/R 自动加载线路    A 打开文件夹 / 选择剧集    B 返回",30,373);
    if(view==View::Shares)uiText.draw(detail.shares.empty()?"暂无可用线路":"线路未加载，按 A 重试",30,420);
    else{
        first=(selected/8)*8;
        for(size_t i=first;i<std::min(first+8,cloudItems.size());++i){
            int slot=(int)(i-first),x=30+(slot%2)*615,y=412+(slot/2)*47;
            SDL_Rect row{x,y,595,39};SDL_SetRenderDrawColor(r,i==selected?55:28,i==selected?180:46,i==selected&&detailAction<0?150:68,255);SDL_RenderFillRect(r,&row);
            uiText.draw(std::string(cloudItems[i].type==cloud::EntryType::Directory?"[文件夹] ":"")+cloudItems[i].name,x+10,y+10,575,true);
        }
        if(cloudItems.empty())uiText.draw("此目录没有文件",30,420);
    }
}

if(!(view==View::Browse&&categories[category].kind==9))uiText.draw(view==View::Browse?(categories[category].kind==8?"L/R 分类 · 上下选择足球线路 · A 打开":categories[category].kind==10?"L/R 主分类 · X 短剧分类 · ZL/ZR 翻页 · + 刷新 · A 打开剧集":"L/R 分类  ZL/ZR 翻页  + 刷新  X 排序/链接  Y 搜索  A 打开  B 返回"):view==View::SearchHome?"方向键选择 · A 输入/搜索 · X 退格 · 右键进入候选 · B 返回":"方向键 选择  L/R 来源或线路  A 确认  B 逐级返回",40,670);
if(playerFullscreen){SDL_SetRenderDrawColor(r,8,13,22,255);SDL_RenderClear(r);drawLogin({300,35,680,640},true);}
if(detailFieldOpen){
    auto lines=summaryLines(detailFieldText);size_t maxScroll=lines.size()>10?lines.size()-10:0;
    if((k&HidNpadButton_Down)&&detailFieldScroll<maxScroll)++detailFieldScroll;
    if((k&HidNpadButton_Up)&&detailFieldScroll)--detailFieldScroll;
    if(k&(HidNpadButton_B|HidNpadButton_A))detailFieldOpen=false;
    k=0;
}else if(summaryOpen){
    SDL_SetRenderDrawBlendMode(r,SDL_BLENDMODE_BLEND);SDL_SetRenderDrawColor(r,0,0,0,190);SDL_Rect dim{0,0,1280,720};SDL_RenderFillRect(r,&dim);
    SDL_SetRenderDrawColor(r,28,42,59,255);SDL_Rect dialog{110,110,1060,480};SDL_RenderFillRect(r,&dialog);
    uiText.draw("简介 · "+detail.title,140,135,990,true);
    auto lines=summaryLines(detail.description);
    for(size_t i=summaryScroll;i<std::min(summaryScroll+10,lines.size());++i)uiText.draw(lines[i],140,185+(int)(i-summaryScroll)*31,990,true);
    uiText.draw("↑ / ↓ 滚动    A / B 关闭    "+std::to_string(summaryScroll+1)+" / "+std::to_string(lines.size()),140,550,990);
    SDL_SetRenderDrawBlendMode(r,SDL_BLENDMODE_NONE);
}
if(detailFieldOpen){
    SDL_SetRenderDrawBlendMode(r,SDL_BLENDMODE_BLEND);SDL_SetRenderDrawColor(r,0,0,0,190);SDL_Rect dim{0,0,1280,720};SDL_RenderFillRect(r,&dim);
    SDL_SetRenderDrawColor(r,28,42,59,255);SDL_Rect dialog{110,110,1060,480};SDL_RenderFillRect(r,&dialog);
    uiText.draw(detailFieldTitle+" · "+detail.title,140,135,990,false);
    auto lines=summaryLines(detailFieldText);
    for(size_t i=detailFieldScroll;i<std::min(detailFieldScroll+10,lines.size());++i)uiText.draw(lines[i],140,185+(int)(i-detailFieldScroll)*31,990,false);
    uiText.draw("↑ / ↓ 滚动    A / B 关闭    "+std::to_string(detailFieldScroll+1)+" / "+std::to_string(lines.size()),140,550,990,false);
    SDL_SetRenderDrawBlendMode(r,SDL_BLENDMODE_NONE);
}
if(resourceLoading){
    SDL_SetRenderDrawColor(r,18,24,38,255);SDL_RenderClear(r);
    uiText.draw("正在加载影片详情",40,35,1200,true);
    uiText.draw("已接收 A 键，请稍候…",40,90,1200,true);
    unsigned dots=(SDL_GetTicks()/350)%4;
    uiText.draw("正在连接影片来源"+std::string(dots,'.'),40,145,1200,true);
}
if(historyDeletePrompt&&historyDeleteIndex<historyCards().size()){
    SDL_SetRenderDrawBlendMode(r,SDL_BLENDMODE_BLEND);SDL_SetRenderDrawColor(r,0,0,0,190);SDL_Rect dim{0,0,1280,720};SDL_RenderFillRect(r,&dim);
    SDL_SetRenderDrawColor(r,28,42,59,255);SDL_Rect dialog{350,245,580,230};SDL_RenderFillRect(r,&dialog);
    const auto& record=*historyCards()[historyDeleteIndex];
    uiText.draw("删除这部剧的观看记录？",390,285,500,true);
    uiText.draw(record.item.title,390,335,500,true);
    SDL_SetRenderDrawColor(r,55,180,150,255);SDL_Rect confirm{390,395,220,48};SDL_RenderFillRect(r,&confirm);
    SDL_SetRenderDrawColor(r,46,68,88,255);SDL_Rect cancel{670,395,220,48};SDL_RenderFillRect(r,&cancel);
    uiText.draw("A 删除",455,408,130,true);uiText.draw("B 取消",735,408,130,true);
    SDL_SetRenderDrawBlendMode(r,SDL_BLENDMODE_NONE);
}
if(miguTeamPicker){
    SDL_SetRenderDrawBlendMode(r,SDL_BLENDMODE_BLEND);SDL_SetRenderDrawColor(r,0,0,0,190);SDL_Rect shade{0,0,1280,720};SDL_RenderFillRect(r,&shade);
    SDL_SetRenderDrawColor(r,23,34,50,255);SDL_Rect box{170,70,940,575};SDL_RenderFillRect(r,&box);
    uiText.draw("选择球队 · A 确定 · B 取消",205,95,850,true);
    const size_t firstTeam=(miguTeamSelected/18)*18;
    for(size_t i=firstTeam;i<std::min(firstTeam+18,miguTeams.size());++i){const int slot=(int)(i-firstTeam);SDL_Rect row{195+(slot%2)*445,142+(slot/2)*52,425,43};SDL_SetRenderDrawColor(r,i==miguTeamSelected?55:28,i==miguTeamSelected?150:46,i==miguTeamSelected?125:68,255);SDL_RenderFillRect(r,&row);uiText.draw(miguTeams[i].second,row.x+16,row.y+12,row.w-32,true);}
}
if(view==View::Browse&&category==0&&!resourceLoading)uiText.draw("− 设置",1130,62,110,true);
if(lastEpisodeNoticeUntil&&!SDL_TICKS_PASSED(SDL_GetTicks(),lastEpisodeNoticeUntil)){
    SDL_SetRenderDrawBlendMode(r,SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(r,8,13,22,225);
    SDL_Rect messageBox{430,304,420,112};SDL_RenderFillRect(r,&messageBox);
    const std::string message="已经是最后一集";
    uiText.draw(message,(1280-uiText.width(message))/2,345,400,true);
    SDL_SetRenderDrawBlendMode(r,SDL_BLENDMODE_NONE);
}
SDL_RenderPresent(r);}
if(subscriptionBoot.thread)SDL_WaitThread(subscriptionBoot.thread,nullptr);
miguPlaybackLoader.shutdown();miguClipsLoader.shutdown();miguScheduleLoader.shutdown();
if(!playbackSource.url.empty()){std::string ignored;cleanupPlayback(ignored);}
baiduPlaybackLoader.shutdown();cloudLineLoader.shutdown();baiduLogin.shutdown();quarkLogin.shutdown();
detailLoader.shutdown();searchLoader.shutdown();sourceConfigLoader.shutdown();hotSearchLoader.shutdown();
suggestionLoader.shutdown();catalogLoader.shutdown();posters.shutdown();
youtube.shutdown();youtubeTunnel->stop();http.shutdown();
if(youtubeLogo)SDL_DestroyTexture(youtubeLogo);
if(heartEmoji)SDL_DestroyTexture(heartEmoji);
if(boomEmoji)SDL_DestroyTexture(boomEmoji);
if(sparkleEmoji)SDL_DestroyTexture(sparkleEmoji);
if(melonEmoji)SDL_DestroyTexture(melonEmoji);
uiText.clear();SDL_DestroyRenderer(r);SDL_DestroyWindow(w);
closeFonts();
if(netReady){avformat_network_deinit();curl_global_cleanup();socketExit();}
SDL_Quit();return 0;
}



