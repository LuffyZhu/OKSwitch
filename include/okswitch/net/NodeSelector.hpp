#pragma once
#include <memory>
#include <optional>
#include "okswitch/net/TrojanSubscription.hpp"

namespace okswitch::net {
bool probeYoutubeProxy(HttpClient& http,const std::string& proxyUrl,std::string& error,
                       const std::atomic<bool>* cancel=nullptr,Uint32* elapsedMs=nullptr);
// Modern settings identify a node by name with an index as a tie breaker.
// Older settings only contain the index. A vanished name needs a new choice.
std::optional<size_t> savedNodeIndex(const std::vector<TrojanNode>& nodes,
                                     size_t index,const std::string& name);
std::vector<size_t> nodeCandidates(const std::vector<TrojanNode>& nodes,const std::vector<int>& latency);

// Own a separate tunnel during selection. The caller swaps it in only after
// a successful probe and a durable settings write. The old route stays live.
struct NodeSelection {
    HttpClient& http;
    const std::vector<TrojanNode>& nodes;
    const std::vector<size_t> candidates;
    const bool automatic;
    NodeSelection(HttpClient& client,const std::vector<TrojanNode>& available,
                  std::vector<size_t> shortlist,bool automaticMode);
    std::atomic<bool> cancel{false},done{false};
    std::atomic<size_t> step{0}; // Each candidate has a validation and a download step.
    size_t selected=0;
    Uint32 sampleMs=0;
    std::unique_ptr<TrojanSocksProxy> winner;
    std::string error;
    static int run(void* context);
};
}
