// Uses VideoPlayer.cpp with SDL software rendering, dummy audio and a loopback HTTP proxy.
#include "okswitch/media/VideoPlayer.hpp"
#include "okswitch/media/YouTubeRecovery.hpp"
#include <switch.h>
#include <curl/curl.h>
#include <thread>
#include <chrono>
#include <iostream>
#include <stdexcept>
using namespace okswitch;
#define CHECK(x) do { if(!(x)) throw std::runtime_error(#x); } while(false)
int main(int argc,char** argv){
    CHECK(argc==2);
    const std::string proxy=argv[1];
    CHECK(proxy.rfind("http://127.0.0.1:",0)==0);
    SDL_setenv("SDL_AUDIODRIVER","dummy",1);
    CHECK(SDL_Init(SDL_INIT_TIMER|SDL_INIT_AUDIO)==0&&curl_global_init(CURL_GLOBAL_DEFAULT)==0);
    auto* canvas=SDL_CreateRGBSurfaceWithFormat(0,320,180,32,SDL_PIXELFORMAT_RGBA32);
    auto* renderer=SDL_CreateSoftwareRenderer(canvas);CHECK(renderer);
    const std::string base="http://fixture.googlevideo.com/";
    media::PlaybackOptions options;
    std::atomic<bool> decoding{false};
    int checkpoints=0;
    double saved=0;
    options.onProgress=[&](const media::PlaybackResult& result){
        if(result.presented&&!result.completed){++checkpoints;saved=result.positionSeconds;}
    };
    auto play=[&](std::string video,std::string audio){
        cloud::PlaybackSource source;
        source.url=base+video;
        if(!audio.empty())source.audioUrl=base+audio;
        source.proxyUrl=proxy;source.forceSoftwareVideo=true;
        const auto start=SDL_GetTicks64();
        auto result=media::VideoPlayer::play(renderer,source,options,[&](const std::string& msg){
            if(msg.find("正在解码第一帧")!=std::string::npos)decoding=true;
        },[](const std::string&,int,int,int){});
        std::cout<<video<<" / "<<audio<<": elapsed "<<SDL_GetTicks64()-start<<"ms, "
            <<result.positionSeconds<<" of "<<result.durationSeconds<<" s, first video/audio "
            <<result.firstFrameSeconds<<"/"<<result.firstAudioSeconds<<" "<<result.error<<std::endl;
        CHECK(!hostMediaPlaying);
        return result;
    };
    for(bool audioDenied:{true,false}){
        const auto start=SDL_GetTicks64();
        auto blocked=play(audioDenied?"delayed.mp4":"denied",audioDenied?"denied":"delayed.m4a");
        CHECK(!blocked.presented&&!blocked.completed&&blocked.failure==media::PlaybackFailure::Forbidden);
        CHECK(SDL_GetTicks64()-start<3800);
    }
    CHECK(checkpoints==0);
    auto normal=play("short.mp4","silence.m4a");
    CHECK(normal.completed&&normal.presented&&normal.positionSeconds>1.5&&normal.error.empty());
    const auto expired=play("expired.mp4","silence.m4a");
    CHECK(!expired.completed&&expired.presented&&expired.failure==media::PlaybackFailure::Forbidden);
    CHECK(expired.positionSeconds>1.0&&expired.positionSeconds<5);
    media::YouTubeRecovery recovery;
    CHECK(recovery.after(expired,0,true)==media::YouTubeRecovery::Action::Refresh);
    CHECK(recovery.resumeSeconds==expired.positionSeconds);
    for(double target:{recovery.resumeSeconds,7.25,7.78,0.64}){
        options.resumeSeconds=target;
        decoding=false;
        std::thread exitSoon([&]{
            for(int i=0;i<500&&!decoding;i++)SDL_Delay(10);
            SDL_Delay(target==7.78?1400:840);hostActive=false;
        });
        const auto resumed=play(target==7.78?"resume.mp4":"video.mp4","silence.m4a");
        exitSoon.join();hostActive=true;
        CHECK(resumed.error.empty()&&!resumed.completed&&resumed.presented);
        CHECK(resumed.positionSeconds>=target-0.04&&resumed.positionSeconds<target+2.0);
        CHECK(resumed.firstFrameSeconds>=target-0.021&&resumed.firstFrameSeconds<=target+0.041);
        CHECK(resumed.firstAudioSeconds>=target-0.011&&resumed.firstAudioSeconds<=target+0.04);
        CHECK(checkpoints==0);
    }
    options.resumeSeconds=0;
    auto longVideo=play("long.mp4","");
    CHECK(longVideo.completed&&longVideo.presented&&checkpoints==1&&saved>43&&saved<48);
    std::cout<<"player: dual track startup, denial, midstream 403, resume and real-time checkpoint OK\n";
    SDL_DestroyRenderer(renderer);SDL_FreeSurface(canvas);SDL_Quit();curl_global_cleanup();
}
