#include "okswitch/media/CatalogLoader.hpp"
#include <iostream>
#include <stdexcept>
using namespace okswitch;
#define CHECK(expr) do { if(!(expr)) throw std::runtime_error(#expr); } while(false)
namespace {
std::atomic<Uint64> ticks{1};
std::atomic<bool> hold{false},fail{false};
std::atomic<int> requests{0};
Uint64 now(){return ticks.load();}
template<class F> void waitFor(F ready){
    const auto started=SDL_GetTicks64();
    while(!ready()){CHECK(SDL_GetTicks64()-started<3000);SDL_Delay(1);}
}
}
namespace okswitch::net {
HttpClient::HttpClient()=default;
HttpClient::~HttpClient()=default;
}
namespace okswitch::media {
MediaSource::MediaSource(net::HttpClient& client,std::function<std::string()>):httpClient_(client){}
SearchResponse MediaSource::catalog(const std::string& endpoint,const std::atomic<bool>* cancel)const{
    const auto number=++requests;
    while(hold&&!cancel->load())SDL_Delay(1);
    // Simulate a provider completing successfully even after a late cancellation.
    SearchResponse response;response.succeeded=!fail;
    if(response.succeeded){
        SearchResult item;item.title=endpoint+"-"+std::to_string(number);response.items.push_back(item);
    }else response.error="timeout";
    return response;
}
}
int main(){
    CHECK(SDL_Init(SDL_INIT_TIMER)==0);
    net::HttpClient http;media::MediaSource source(http);
    using State=media::CatalogLoader::State;
    media::CatalogLoader loader(source,now);
    State state;media::SearchResponse page;
    auto fetch=[&](const std::string& key){
        loader.request(key);waitFor([&]{return loader.poll(page,&state);});
        CHECK(page.succeeded&&state==State::Ready);
    };
    fetch("films");CHECK(requests==1);
    ticks+=299999;fetch("films");CHECK(requests==1);
    ++ticks;hold=true;
    loader.request("films");CHECK(loader.poll(page,&state));
    CHECK(state==State::Refreshing&&page.items[0].title=="films-1");
    waitFor([]{return requests==2;});
    loader.request("films");CHECK(loader.refresh());hold=false;
    waitFor([&]{return loader.poll(page,&state);});
    CHECK(page.items[0].title=="films-2"&&state==State::Ready&&requests==2);
    fail=true;CHECK(loader.refresh());waitFor([&]{return loader.poll(page,&state);});
    CHECK(page.succeeded&&state==State::CachedAfterError&&page.items[0].title=="films-2");
    fail=false;CHECK(loader.refresh());waitFor([&]{return loader.poll(page,&state);});
    CHECK(state==State::Ready&&page.items[0].title=="films-4");
    hold=true;loader.request("old");waitFor([]{return requests==5;});
    loader.request("new");waitFor([]{return requests==6;});hold=false;
    waitFor([&]{return loader.poll(page,&state);});
    CHECK(page.items[0].title=="new-6");
    fetch("old");CHECK(requests==7);
    fetch("okswitch:suggest:a");ticks+=60000;fetch("okswitch:suggest:a");CHECK(requests==9);
    loader.cancel();CHECK(!loader.refresh()&&!loader.poll(page));
    for(int i=0;i<16;++i)fetch("p"+std::to_string(i));
    const auto base=requests.load();
    fetch("p0");fetch("p16");fetch("p0");CHECK(requests==base+1);
    fetch("p1");CHECK(requests==base+2);
    loader.shutdown();SDL_Quit();
    std::cout<<"catalog: TTL, refresh, stale fallback, request coalescing, cancellation, LRU OK\n";
}
