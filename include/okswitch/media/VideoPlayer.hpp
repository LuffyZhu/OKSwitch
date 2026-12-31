#pragma once

#include "okswitch/cloud/CloudDriveProvider.hpp"
#include <SDL2/SDL.h>
#include <string>
#include <functional>
#include <vector>

namespace okswitch::media
{
enum class PlaybackFailure { Other, Connection, Forbidden };

struct PlaybackResult
{
    bool opened = false;
    bool presented = false;
    bool completed = false;
    // Media timestamps at the actual first presentation / first audio queue.
    // Negative means that the track was absent or no timestamp was available.
    double firstFrameSeconds = -1;
    double firstAudioSeconds = -1;
    double positionSeconds = 0;
    double durationSeconds = 0;
    int introSkipSeconds = 0;
    int outroSkipSeconds = 0;
    int volumePercent = 100;
    int episodeDelta = 0;
    int requestedQualityIndex = -1;
    std::string requestedLiveChannelId;
    PlaybackFailure failure = PlaybackFailure::Other;
    std::string error;
};

struct LiveChannelMenuItem
{
    std::string id;
    std::string name;
    std::string group;
    bool favorite = false;
};

struct PlaybackOptions
{
    std::string displayTitle;
    double resumeSeconds = 0;
    int introSkipSeconds = 0;
    int outroSkipSeconds = 0;
    int volumePercent = 100;
    bool canPrevious = false;
    bool canNext = false;
    std::vector<std::string> liveQualityLabels;
    std::vector<LiveChannelMenuItem> liveChannels;
    std::string currentLiveChannelId;
    std::function<bool(const std::string&)> toggleLiveFavorite;
    int currentQualityIndex = 0;
    std::function<int(const std::string&)> measureText;
    std::function<void(int, int, int)> onPreferencesChanged;
    // Runs on a single background writer. It is joined before play() returns.
    std::function<void(const PlaybackResult&)> onProgress;
    std::function<void()> openSettings;
};

class VideoPlayer
{
public:
    static PlaybackResult play(
        SDL_Renderer* renderer,
        const cloud::PlaybackSource& source,
        const PlaybackOptions& options,
        const std::function<void(const std::string&)>& showStatus,
        const std::function<void(const std::string&, int, int, int)>& drawText);
};
}
