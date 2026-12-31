#pragma once
#include <SDL2/SDL.h>
#include <atomic>
#include <unordered_map>
#include "okswitch/media/MediaSource.hpp"

namespace okswitch::media {
// One pending request: rapid navigation replaces work that has not started.
class CatalogLoader {
public:
    enum class State { Ready, Refreshing, CachedAfterError };
    using Clock=Uint64 (*)();
    explicit CatalogLoader(MediaSource& source,Clock clock=SDL_GetTicks64);
    ~CatalogLoader();
    void request(const std::string& endpoint);
    bool refresh();
    void cancel();
    bool poll(SearchResponse& result,State* state=nullptr);
    void shutdown();
private:
    static int entry(void* self);
    int run();
    void requestLocked(const std::string& endpoint,bool force);
    MediaSource& source_;
    Clock now_;
    State state_=State::Ready;
    bool loading_=false;
    SDL_mutex* mutex_=nullptr;
    SDL_cond* condition_=nullptr;
    SDL_Thread* thread_=nullptr;
    bool stopping_=false, pending_=false, ready_=false;
    std::atomic<bool> cancel_{false};
    unsigned serial_=0;
    std::string endpoint_;
    SearchResponse result_;
    struct Entry {
        SearchResponse result;
        Uint64 createdAt,lastUsed;
    };
    Uint64 lastUse_=0;
    std::unordered_map<std::string,Entry> cache_;
};
}
