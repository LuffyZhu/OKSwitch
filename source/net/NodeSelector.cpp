#include "okswitch/net/NodeSelector.hpp"
#include "okswitch/net/HttpClient.hpp"
#include <algorithm>
#include <tuple>
#include <utility>

namespace okswitch::net {
bool probeYoutubeProxy(HttpClient& http,const std::string& proxyUrl,std::string& error,
                       const std::atomic<bool>* cancel,Uint32* elapsedMs){
    if(proxyUrl.empty()){error="本地代理未就绪";return false;}
    HttpRequest request;
    request.url="https://www.youtube.com/generate_204";
    request.proxyUrl=proxyUrl;request.cancel=cancel;
    request.connectTimeoutSeconds=cancel?3:5;
    request.timeoutSeconds=cancel?5:9;
    request.closeConnection=cancel!=nullptr;
    request.followRedirects=false;
    request.maxResponseBytes=4096;
    const auto response=http.get(request);
    if(elapsedMs)*elapsedMs=response.elapsedMs;
    if(response.succeeded&&response.statusCode==204)return true;
    error="节点无法连接 YouTube";
    if(!response.error.empty())error+=" · "+response.error;
    else if(response.statusCode)error+="（HTTP "+std::to_string(response.statusCode)+"）";
    return false;
}

std::optional<size_t> savedNodeIndex(const std::vector<TrojanNode>& nodes,
                                     size_t index,const std::string& name){
    if (nodes.empty()) return std::nullopt;
    if (index<nodes.size() && (name.empty() || nodes[index].name==name)) return index;
    if (name.empty()){
        const auto verified=std::find_if(nodes.begin(),nodes.end(),[](const auto& node){
            return !node.allowInsecure;
        });
        return verified==nodes.end()?0:static_cast<size_t>(verified-nodes.begin());
    }
    std::optional<size_t> match;
    for(size_t i=0;i<nodes.size();++i){
        if(nodes[i].name!=name)continue;
        if(match)return std::nullopt;
        match=i;
    }
    return match;
}

std::vector<size_t> nodeCandidates(const std::vector<TrojanNode>& nodes,const std::vector<int>& latency){
    std::vector<size_t> result;
    if(nodes.size()!=latency.size())return result;
    for(size_t i=0;i<nodes.size();++i)if(latency[i]>=-2)result.push_back(i);
    const auto rank=[&](size_t index){
        const auto delay=latency[index];
        // Keep measured successes first and preserve subscription order on ties.
        return std::make_tuple(delay<0,nodes[index].allowInsecure,std::max(delay,0));
    };
    std::stable_sort(result.begin(),result.end(),[&](size_t a,size_t b){return rank(a)<rank(b);});
    if(result.size()>3)result.resize(3);
    return result;
}

NodeSelection::NodeSelection(HttpClient& client,const std::vector<TrojanNode>& available,
                             std::vector<size_t> shortlist,bool automaticMode)
    :http(client),nodes(available),candidates(std::move(shortlist)),automatic(automaticMode){}

int NodeSelection::run(void* context){
    auto& test=*static_cast<NodeSelection*>(context);
    std::tuple<bool,bool,Uint64> best;
    const auto started=SDL_GetTicks64();
    for(size_t i=0;i<test.candidates.size()&&!test.cancel.load();++i){
        if(i&&SDL_GetTicks64()-started>=18000)break;
        test.step.store(i*2);
        const size_t index=test.candidates[i];
        if(index>=test.nodes.size())continue;
        const auto& node=test.nodes[index];
        auto tunnel=std::make_unique<TrojanSocksProxy>();
        if(!tunnel->start(node,test.error))continue;
        Uint32 connectMs=0;
        if(test.cancel.load()||!probeYoutubeProxy(test.http,tunnel->proxyUrl(),test.error,&test.cancel,&connectMs))continue;
        if(test.cancel.load())break;
        Uint32 sampleMs=0;
        Uint64 estimate=connectMs;
        if(test.automatic){
            test.step.store(i*2+1);
            // Same anonymous origin for all candidates. No cookies, account
            // tokens, video URLs or third-party speed test services are used.
            HttpRequest request;
            request.url="https://www.youtube.com/";
            request.proxyUrl=tunnel->proxyUrl();request.cancel=&test.cancel;
            request.closeConnection=true;request.followRedirects=false;
            request.maxResponseBytes=128u*1024u;request.samplePrefix=true;
            request.connectTimeoutSeconds=3;request.timeoutSeconds=5;
            const auto sample=test.http.get(request);
            if(test.cancel.load())break;
            if(sample.succeeded&&sample.statusCode==200&&sample.body.size()==request.maxResponseBytes){
                sampleMs=std::max<Uint32>(1,sample.elapsedMs);
                const auto first=std::min(sampleMs,sample.firstByteMs);
                // Estimate time for the first MiB, charging setup once. Latency
                // alone favors nodes with good handshakes but slow transfers.
                estimate=first+8ull*std::max<Uint32>(1,sampleMs-first);
            }
        }
        // Prefer certificate verification. If all samples fail, the fastest
        // validated 204 is still usable and reported as a latency-only choice.
        const auto rank=std::make_tuple(node.allowInsecure,!sampleMs,estimate);
        if(!test.winner||rank<best){
            test.winner=std::move(tunnel);test.selected=index;test.sampleMs=sampleMs;best=rank;
        }
    }
    if(test.cancel.load())test.winner.reset();
    if(test.winner)test.error.clear();
    test.done.store(true);
    return 0;
}
}
