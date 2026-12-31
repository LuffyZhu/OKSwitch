#pragma once
#include "okswitch/media/VideoPlayer.hpp"

namespace okswitch::media {
// One recovery budget per video, shared across URL refresh and the backup stream.
struct YouTubeRecovery {
    enum class Action { Stop, Refresh, Fallback };
    bool refreshed = false;
    bool usedFallback = false;
    double resumeSeconds = -1;

    Action after(const PlaybackResult& result, double startSeconds, bool hasFallback) {
        if(result.completed || result.error.empty() || result.failure==PlaybackFailure::Other)
            return Action::Stop;
        // A rewind can legitimately move behind the original resume point.
        // An open failure, in contrast, has no displayed frame to save.
        resumeSeconds=result.presented?result.positionSeconds:startSeconds;
        if(result.failure==PlaybackFailure::Forbidden && !refreshed){
            refreshed=true;
            return Action::Refresh;
        }
        if(hasFallback && !usedFallback){
            usedFallback=true;
            return Action::Fallback;
        }
        return Action::Stop;
    }
};
}
