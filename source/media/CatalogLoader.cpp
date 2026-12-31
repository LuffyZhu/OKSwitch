#include "okswitch/media/CatalogLoader.hpp"
#include <algorithm>
namespace okswitch::media {
namespace {
Uint64 lifetime(const std::string& endpoint){
    if(endpoint.rfind("okswitch:suggest:",0)==0)return 60*1000;
    if(endpoint=="okswitch:360-hot")return 120*1000;
    return 5*60*1000;
}
}
CatalogLoader::CatalogLoader(MediaSource& source,Clock clock):source_(source),now_(clock) {
    mutex_=SDL_CreateMutex();condition_=SDL_CreateCond();
    if(mutex_&&condition_)thread_=SDL_CreateThread(entry,"catalog",this);
}
CatalogLoader::~CatalogLoader(){shutdown();}
void CatalogLoader::shutdown(){
    if(mutex_){
        SDL_LockMutex(mutex_);stopping_=true;cancel_.store(true);
        if(condition_)SDL_CondSignal(condition_);
        SDL_UnlockMutex(mutex_);
    }
    if(thread_){SDL_WaitThread(thread_,nullptr);thread_=nullptr;}
    if(condition_){SDL_DestroyCond(condition_);condition_=nullptr;}
    if(mutex_){SDL_DestroyMutex(mutex_);mutex_=nullptr;}
}
void CatalogLoader::request(const std::string& endpoint){
    if(!mutex_)return;
    SDL_LockMutex(mutex_);
    requestLocked(endpoint,false);
    SDL_UnlockMutex(mutex_);
}
bool CatalogLoader::refresh(){
    if(!mutex_)return false;
    SDL_LockMutex(mutex_);
    const bool possible=!endpoint_.empty()&&thread_&&!stopping_;
    if(possible)requestLocked(endpoint_,true);
    SDL_UnlockMutex(mutex_);
    return possible;
}
void CatalogLoader::cancel(){
    if(!mutex_)return;
    SDL_LockMutex(mutex_);
    ++serial_;cancel_.store(true);pending_=ready_=loading_=false;endpoint_.clear();
    SDL_UnlockMutex(mutex_);
}
void CatalogLoader::requestLocked(const std::string& endpoint,bool force){
    if(stopping_||(loading_&&endpoint==endpoint_))return;
    ++serial_;endpoint_=endpoint;cancel_.store(true);ready_=pending_=loading_=false;
    state_=State::Ready;
    const auto found=cache_.find(endpoint);
    if(found!=cache_.end()){
        found->second.lastUsed=++lastUse_;
        const bool fresh=now_()-found->second.createdAt<lifetime(endpoint);
        // Suggestions must match the current input. Never replace a user's
        // selection with a delayed second suggestion set.
        if(!force&&fresh){result_=found->second.result;ready_=true;return;}
        if(!force&&endpoint.rfind("okswitch:suggest:",0)!=0){
            result_=found->second.result;ready_=true;state_=State::Refreshing;
        }
    }
    if(!thread_){
        if(!ready_)result_={};
        state_=ready_?State::CachedAfterError:State::Ready;
        result_.error="无法启动目录加载";ready_=true;
    }else{pending_=loading_=true;SDL_CondSignal(condition_);}
}
bool CatalogLoader::poll(SearchResponse& result,State* state){
    if(!mutex_){result={};result.error="目录初始化失败";return true;}
    SDL_LockMutex(mutex_);
    const bool ready=ready_;
    if(ready){
        result=std::move(result_);ready_=false;
        if(state)*state=state_;
    }
    SDL_UnlockMutex(mutex_);return ready;
}
int CatalogLoader::entry(void* self){return static_cast<CatalogLoader*>(self)->run();}
int CatalogLoader::run(){
    for(;;){
        SDL_LockMutex(mutex_);
        while(!pending_&&!stopping_)SDL_CondWait(condition_,mutex_);
        if(stopping_){SDL_UnlockMutex(mutex_);return 0;}
        const auto endpoint=endpoint_;const unsigned serial=serial_;
        pending_=false;cancel_.store(false);SDL_UnlockMutex(mutex_);
        auto result=source_.catalog(endpoint,&cancel_);
        SDL_LockMutex(mutex_);
        if(!stopping_&&serial==serial_&&!cancel_.load()){
            loading_=false;state_=State::Ready;
            if(result.succeeded){
                if(cache_.size()>=16&&!cache_.count(endpoint)){
                    const auto oldest=std::min_element(cache_.begin(),cache_.end(),[](const auto& a,const auto& b){
                        return a.second.lastUsed<b.second.lastUsed;
                    });
                    cache_.erase(oldest);
                }
                cache_[endpoint]={result,now_(),++lastUse_};
            }else if(auto old=cache_.find(endpoint);old!=cache_.end()&&endpoint.rfind("okswitch:suggest:",0)!=0){
                auto error=std::move(result.error);
                result=old->second.result;result.error=std::move(error);
                state_=State::CachedAfterError;
            }
            result_=std::move(result);ready_=true;
        }
        SDL_UnlockMutex(mutex_);
    }
}
}
