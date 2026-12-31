// Paired with media_input.py. The fixture server provides all media via loopback.
#include <SDL2/SDL.h>
#include "okswitch/media/CurlVideoInput.hpp"
#include "okswitch/media/YouTubeRecovery.hpp"
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
}
#include <chrono>
#include <iostream>
#include <stdexcept>
using namespace okswitch;
using media::CurlVideoInput;
using Clock = std::chrono::steady_clock;
#define CHECK(x) do { if(!(x)) throw std::runtime_error(#x); } while(false)

static cloud::PlaybackSource fixture(const std::string& proxy, const std::string& variant) {
    CHECK(proxy.rfind("http://127.0.0.1:",0)==0);
    cloud::PlaybackSource src;
    src.url="http://fixture.googlevideo.com/"+variant;
    src.proxyUrl=proxy;
    return src;
}

static void play(const std::string& proxy, const std::string& variant) {
    CurlVideoInput input(fixture(proxy,variant),[] {return false;});
    auto* format=avformat_alloc_context();
    auto* io=avio_alloc_context(static_cast<unsigned char*>(av_malloc(32768)),32768,0,
        &input,CurlVideoInput::read,nullptr,CurlVideoInput::seek);
    CHECK(format && io);
    format->pb=io;format->flags|=AVFMT_FLAG_CUSTOM_IO|AVFMT_FLAG_NONBLOCK;
    const auto start=Clock::now();
    CHECK(avformat_open_input(&format,nullptr,nullptr,nullptr)>=0);
    const int stream=av_find_best_stream(format,AVMEDIA_TYPE_VIDEO,-1,-1,nullptr,0);
    CHECK(stream>=0);
    const auto* params=format->streams[stream]->codecpar;
    const auto* decoder=avcodec_find_decoder(params->codec_id);
    auto* codec=avcodec_alloc_context3(decoder);
    CHECK(codec && avcodec_parameters_to_context(codec,params)>=0 && avcodec_open2(codec,decoder,nullptr)>=0);
    auto* packet=av_packet_alloc();
    auto* frame=av_frame_alloc();
    auto nextFrame=[&](){
        while(av_read_frame(format,packet)>=0){
            const int status=avcodec_send_packet(codec,packet);
            av_packet_unref(packet);
            CHECK(status>=0);
            if(avcodec_receive_frame(codec,frame)>=0){
                const double time=frame->best_effort_timestamp*av_q2d(format->streams[stream]->time_base);
                av_frame_unref(frame);
                return time;
            }
        }
        throw std::runtime_error("unexpected EOF: "+input.error);
    };
    if(variant=="movie.mkv"){
        CHECK(av_seek_frame(format,stream,0,AVSEEK_FLAG_BACKWARD)>=0);
        avformat_flush(format);
    }
    const auto first=nextFrame();
    CHECK(first>=0 && first<0.15);
    std::cout << variant << " first frame " << std::chrono::duration_cast<std::chrono::milliseconds>(
        Clock::now()-start).count() << " ms, bytes " << input.downloadedBytes() << std::endl;
    input.enableNonBlocking();
    for(int i=0;i<60;++i)nextFrame();
    for(int second:{8,2,9}){
        CHECK(avformat_seek_file(format,-1,INT64_MIN,second*AV_TIME_BASE,INT64_MAX,0)>=0);
        avformat_flush(format);avcodec_flush_buffers(codec);
        const auto time=nextFrame();
        CHECK(time>=second-1.1 && time<second+0.2);
    }
    av_packet_free(&packet);av_frame_free(&frame);avcodec_free_context(&codec);
    avformat_close_input(&format);av_freep(&io->buffer);avio_context_free(&io);
}

static void testErrors(const std::string& proxy){
    for(const std::string variant:{"denied","revoked","disconnect","sliced","unknown","whole",
                                   "modified","misaligned","transient","redirect"}){
        std::cout << "Input test " << variant << std::endl;
        CurlVideoInput input(fixture(proxy,variant),[]{return false;});
        unsigned char buf[7001]{};
        size_t total=0;
        int rc;
        while((rc=CurlVideoInput::read(&input,buf,sizeof(buf)))>0){
            for(int i=0;i<rc;++i) CHECK(buf[i]==(total+i)%251);
            total+=rc;
        }
        if(variant=="denied" || variant=="revoked"){
            CHECK(rc==AVERROR(EIO) && input.failedHttpStatus()==403);
            CHECK((total==0)==(variant=="denied"));
        }else if(variant=="modified" || variant=="misaligned"){
            CHECK(rc==AVERROR(EIO) && !input.error.empty());
            CHECK(total==(variant=="modified"?80000u:0u));
        }else{
            CHECK(rc==AVERROR_EOF && total==251*2600 && input.failedHttpStatus()==0);
            CHECK(CurlVideoInput::seek(&input,0,AVSEEK_SIZE)==251*2600);
            if(variant=="whole"){
                CHECK(CurlVideoInput::seek(&input,300000,SEEK_SET)==300000);
                CHECK(CurlVideoInput::read(&input,buf,sizeof(buf))==AVERROR(EIO));
            }
        }
    }
    {
        const auto start=Clock::now();
        bool cancel=true;
        CurlVideoInput input(fixture(proxy,"pause"),[&]{
            return cancel && Clock::now()-start>std::chrono::milliseconds(70);
        });
        unsigned char buf[2048];
        CHECK(CurlVideoInput::read(&input,buf,sizeof(buf))==AVERROR_EXIT);
        CHECK(Clock::now()-start<std::chrono::milliseconds(250));
        cancel=false;
        CHECK(CurlVideoInput::read(&input,buf,sizeof(buf))==sizeof(buf));
        for(size_t i=0;i<sizeof(buf);++i)CHECK(buf[i]==i%251);
        CHECK(CurlVideoInput::seek(&input,8192,SEEK_SET)==8192);
        CHECK(CurlVideoInput::read(&input,buf,sizeof(buf))==sizeof(buf));
        for(size_t i=0;i<sizeof(buf);++i)CHECK(buf[i]==(8192+i)%251);
    }
    std::cout << "PASS bounded ranges, unknown size, redirects, invalid data, 503 and cancelled read\n";
    media::YouTubeRecovery recovery;
    using Action=media::YouTubeRecovery::Action;
    media::PlaybackResult playback;
    playback.failure=media::PlaybackFailure::Forbidden;
    playback.error="403";
    playback.presented=true;playback.positionSeconds=25.25;
    CHECK(recovery.after(playback,507,true)==Action::Refresh && recovery.resumeSeconds==25.25);
    playback.presented=false;playback.positionSeconds=0;
    CHECK(recovery.after(playback,25.25,true)==Action::Fallback && recovery.resumeSeconds==25.25);
    CHECK(recovery.after(playback,25.25,true)==Action::Stop);
    recovery={};
    playback.failure=media::PlaybackFailure::Other;
    CHECK(recovery.after(playback,0,true)==Action::Stop);
    playback.failure=media::PlaybackFailure::Connection;
    CHECK(recovery.after(playback,128,true)==Action::Fallback && recovery.resumeSeconds==128);
    std::cout << "PASS 403 at open and mid-stream, byte-perfect resume, bounded fallback\n";
}

int main(int argc,char** argv){
    CHECK(argc==2);
    CHECK(curl_global_init(CURL_GLOBAL_DEFAULT)==CURLE_OK);
    try{
        testErrors(argv[1]);
        play(argv[1],"fast.mp4");
        play(argv[1],"tail.mp4");
        play(argv[1],"movie.mkv");
    }catch(const std::exception& e){
        std::cerr << "FAIL " << e.what() << std::endl;
        return 1;
    }
    curl_global_cleanup();
    std::cout << "PASS first frame and forward/backward seeking\n";
}
