// Fully local. Fake HTTP replies coordinate the two request workers without using Google.
#include "okswitch/media/YouTubeProvider.hpp"
#include "okswitch/ui/PosterCache.hpp"
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace fs=std::filesystem;
using namespace okswitch;
#define CHECK(expr) do { if(!(expr)) throw std::runtime_error(#expr); } while(false)
namespace {
std::atomic<bool> allowFeed{false},allowPhoto{false},allowPosters{false},allowAhead{false};
std::atomic<int> tokens{0},profiles{0},feeds{0},pictures{0},ahead{0},cancelled{0},unexpectedRequests{0};
template<class Predicate> bool waitUntil(Predicate done,int millis=3000){
    const Uint64 end=SDL_GetTicks64()+millis;
    while(!done()){
        if(SDL_GetTicks64()>=end)return false;
        SDL_Delay(2);
    }
    return true;
}
std::string onePixel(){
    const unsigned char bytes[]{
        0x89,0x50,0x4e,0x47,0x0d,0x0a,0x1a,0x0a,0x00,0x00,0x00,0x0d,0x49,0x48,0x44,0x52,
        0x00,0x00,0x00,0x01,0x00,0x00,0x00,0x01,0x08,0x04,0x00,0x00,0x00,0xb5,0x1c,0x0c,
        0x02,0x00,0x00,0x00,0x0b,0x49,0x44,0x41,0x54,0x78,0xda,0x63,0x64,0xf8,0x0f,0x00,
        0x01,0x05,0x01,0x01,0x27,0x18,0xe3,0x66,0x00,0x00,0x00,0x00,0x49,0x45,0x4e,0x44,
        0xae,0x42,0x60,0x82};
    return {reinterpret_cast<const char*>(bytes),sizeof(bytes)};
}
}
namespace okswitch::net {
HttpClient::HttpClient()=default;
HttpClient::~HttpClient()=default;
HttpResponse HttpClient::get(const HttpRequest& request) const{
    auto mayFinish=[&](const std::atomic<bool>& gate){
        if(!waitUntil([&]{return gate.load()||(request.cancel&&request.cancel->load());}))++unexpectedRequests;
        if(request.cancel&&request.cancel->load()){++cancelled;return false;}
        return true;
    };
    HttpResponse reply;
    reply.statusCode=200;reply.succeeded=true;
    if(request.url.find("/o/oauth2/token")!=std::string::npos){
        ++tokens;reply.body=R"({"access_token":"local-token","expires_in":3600})";
    }else if(request.url.find("/account/accounts_list")!=std::string::npos){
        ++profiles;
        if(!mayFinish(allowPhoto))return {};
        reply.body=R"({"accounts":[
            {"accountPhoto":{"thumbnails":{"thumbnails":[{"width":100,"url":"https://photo.example/not-selected"}]}}},
            {"isSelected":true,"accountPhoto":{"thumbnails":[{"width":512,"url":"https://photo.example/large"},
                {"width":96,"url":"//photo.example/selected"}]}}]})";
    }else if(request.url.find("/youtubei/v1/browse")!=std::string::npos){
        ++feeds;if(!mayFinish(allowFeed))return {};
        reply.body=R"({"responseContext":{"serviceTrackingParams":[{"params":[{"key":"logged_in","value":"1"}]}]},
          "videoRenderer":{"videoId":"abc12345678","title":{"simpleText":"Sample"}}})";
    }else if(request.url.find("/youtubei/v1/player")!=std::string::npos){
        reply.body=R"({"streamingData":{
            "formats":[{"url":"https://test.invalid/360","height":360,"mimeType":"video/mp4 avc1"}],
            "adaptiveFormats":[
                {"url":"https://test.invalid/720","height":720,"mimeType":"video/mp4 avc1"},
                {"url":"https://test.invalid/1080","height":1080,"mimeType":"video/mp4 avc1"},
                {"url":"https://test.invalid/audio","bitrate":129000,"mimeType":"audio/mp4 mp4a"}
            ]}})";
    }else if(request.url.find("https://i.ytimg.com/")==0){
        if(request.url.find("ahead")!=std::string::npos){
            ++ahead;if(!mayFinish(allowAhead))return {};
        }else{++pictures;if(!mayFinish(allowPosters))return {};}
        reply.body=onePixel();
    }else{++unexpectedRequests;return {};}
    return reply;
}
}
int main(){
    const auto old=fs::current_path();
    const auto dir=fs::temp_directory_path()/("okswitch-feed-"+
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    CHECK(fs::create_directory(dir));fs::current_path(dir);
    CHECK(SDL_Init(SDL_INIT_TIMER)==0);
    std::ofstream("youtube-oauth.json")<<R"({"installed":{"client_id":"local","client_secret":"stub"}})";
    std::ofstream("youtube-tv-session.json")<<R"({"refresh_token":"stub"})";
    net::HttpClient http;
    {
        media::YouTubeProvider provider(http);
        CHECK(provider.signedIn());
        provider.home();
        CHECK(waitUntil([]{return profiles==1&&feeds==1;}));
        allowPhoto=true;
        CHECK(waitUntil([&]{return provider.profileImage()=="https://photo.example/selected";}));
        CHECK(tokens==1);
        media::YouTubeResult result;
        CHECK(!provider.poll(result));
        allowFeed=true;
        CHECK(waitUntil([&]{return provider.poll(result);}));
        CHECK(result.succeeded&&result.items.size()==1);
        provider.home();CHECK(waitUntil([&]{return provider.poll(result);}));
        CHECK(feeds==2&&tokens==1&&profiles==1);
        const auto revision=provider.settingsRevision();
        provider.setProxy("");provider.reloadConfig();CHECK(provider.settingsRevision()==revision);
    }
    {
        media::YouTubeProvider provider(http);
        CHECK(provider.profileImage()=="https://photo.example/selected");
        allowPhoto=false;allowFeed=false;
        provider.home();CHECK(waitUntil([]{return profiles==2&&feeds==3;}));
        CHECK(provider.signOut());
        CHECK(waitUntil([]{return cancelled==2;}));
        CHECK(!provider.signedIn()&&provider.profileImage().empty()&&!fs::exists("youtube-profile-url.txt"));
        CHECK(!fs::exists("youtube-tv-session.json"));
    }
    {
        media::YouTubeProvider provider(http,"http://localhost:32100",1080);
        media::YouTubeResult result;
        const auto resolve=[&](int requested,int expected){
            provider.playback("local-video",requested);
            CHECK(waitUntil([&]{return provider.poll(result);}));
            CHECK(result.succeeded && result.videoHeight==expected);
            CHECK(result.stream.proxyUrl=="http://localhost:32100");
            CHECK(result.stream.url=="https://test.invalid/"+std::to_string(expected));
            if(expected>360){
                CHECK(result.stream.audioUrl=="https://test.invalid/audio");
                CHECK(result.fallbackHeight==360 && result.fallbackStream.proxyUrl==result.stream.proxyUrl);
            }else CHECK(result.stream.audioUrl.empty() && result.fallbackStream.url.empty());
        };
        resolve(0,1080);
        resolve(720,720);
        resolve(360,360);
        resolve(0,1080); // a previous recovery cannot cap the next video
    }
    SDL_Surface* surface=SDL_CreateRGBSurfaceWithFormat(0,360,240,32,SDL_PIXELFORMAT_RGBA32);
    CHECK(surface);
    SDL_Renderer* renderer=SDL_CreateSoftwareRenderer(surface);CHECK(renderer);
    const std::string cdn="https://i.ytimg.com/";
    {
        ui::PosterCache cache(http,renderer);
        cache.beginFrame(8);
        for(int i=0;i<6;i++)cache.get(cdn+std::to_string(i));
        CHECK(waitUntil([]{return pictures==6;}));
        auto schedule=[&]{
            cache.beginFrame(7);
            for(int i=0;i<6;i++)cache.prefetch(cdn+"ahead"+std::to_string(i));
        };
        schedule();SDL_Delay(30);CHECK(ahead==0);
        allowPosters=true;
        CHECK(waitUntil([&]{schedule();return ahead==2;}));
        schedule();SDL_Delay(30);CHECK(ahead==2);
        for(int i=0;i<6;i++)CHECK(cache.get(cdn+std::to_string(i)));
        cache.clear();CHECK(waitUntil([]{return cancelled==4;}));
        cache.beginFrame(0);cache.prefetch(cdn+"ahead0");SDL_Delay(30);CHECK(ahead==2);
        allowAhead=true;
        CHECK(waitUntil([&]{schedule();return ahead==8&&cache.get(cdn+"ahead5");}));
        CHECK(pictures==6&&ahead==8);
    }
    {
        ui::PosterCache cache(http,renderer);
        CHECK(waitUntil([&]{cache.beginFrame(1);return cache.get(cdn+"0")!=nullptr;}));
        CHECK(pictures==6);
    }
    {
        ui::PosterCache cache(http,renderer);
        allowPosters=false;
        cache.beginFrame(12);
        for(int i=0;i<12;i++)cache.get(cdn+"old"+std::to_string(i));
        CHECK(waitUntil([]{return pictures==12;})); // six in flight and six queued
        cache.retainRequestsForPage({cdn+"old0",cdn+"new"});
        cache.beginFrame(2);
        cache.get(cdn+"old0");
        cache.get(cdn+"new");
        CHECK(waitUntil([]{return cancelled==9&&pictures==13;}));
        // Rapidly return to a URL whose old download was cancelled.
        cache.beginFrame(3);
        cache.get(cdn+"old1");
        allowPosters=true;
        CHECK(waitUntil([&]{
            cache.beginFrame(3);
            return cache.get(cdn+"old0")&&cache.get(cdn+"old1")&&cache.get(cdn+"new");
        }));
        CHECK(pictures==14 && cancelled==9);
        cache.retainRequestsForPage({});
        CHECK(cache.get(cdn+"old0")!=nullptr); // keep successfully decoded textures
    }
    CHECK(unexpectedRequests==0);
    SDL_DestroyRenderer(renderer);SDL_FreeSurface(surface);SDL_Quit();
    fs::current_path(old);fs::remove_all(dir);
    std::cout<<"feed: single token, concurrent avatar and home, persistent image cache, idle prefetch, fast paging and cancellation OK\n";
}
