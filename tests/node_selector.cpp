// Uses no real subscriptions, network, proxy credentials or sockets.
#include "okswitch/net/NodeSelector.hpp"
#include "okswitch/net/HttpClient.hpp"
#include <iostream>
#include <stdexcept>
#include <array>

using namespace okswitch::net;
#define CHECK(expr) do { if(!(expr)) throw std::runtime_error(#expr); } while(false)
namespace {
int tunnels=0;
int downloads=0,checks=0;
std::array<bool,4> connected{true,true,true,true};
std::array<int,4> sampleTimes{500,225,1000,95};
std::array<int,4> firstBytes{100,100,200,90};
std::array<int,4> validationTimes{40,90,15,100};
bool interrupt=false;
}
namespace okswitch::net {
TrojanSocksProxy::~TrojanSocksProxy(){stop();}
bool TrojanSocksProxy::start(const TrojanNode& node,std::string&){
    port_=node.port;++tunnels;return true;
}
void TrojanSocksProxy::stop(){if(port_){--tunnels;port_=0;}}
std::string TrojanSocksProxy::proxyUrl() const{return std::to_string(port_);}
HttpClient::HttpClient()=default;
HttpClient::~HttpClient()=default;
HttpResponse HttpClient::get(const HttpRequest& request)const{
    const size_t index=std::stoul(request.proxyUrl)-1;
    CHECK(index<4);
    CHECK(!request.followRedirects&&request.closeConnection&&request.headers.empty()&&request.body.empty());
    HttpResponse result;
    if(request.url=="https://www.youtube.com/generate_204"){
        ++checks;
        result.succeeded=connected[index];result.statusCode=result.succeeded?204:503;
        result.elapsedMs=validationTimes[index];
    }else{
        ++downloads;
        CHECK(request.url=="https://www.youtube.com/"&&request.samplePrefix&&request.maxResponseBytes==128*1024);
        if(interrupt)const_cast<std::atomic<bool>*>(request.cancel)->store(true);
        result.succeeded=true;result.statusCode=200;
        result.body.resize(sampleTimes[index]>0?request.maxResponseBytes:42);
        result.elapsedMs=sampleTimes[index];result.firstByteMs=firstBytes[index];
    }
    return result;
}
}
int main(){
    std::vector<TrojanNode> nodes(4);
    for(int i=0;i<4;++i)nodes[i].port=i+1;
    nodes[3].allowInsecure=true;
    for(size_t i=0;i<nodes.size();++i)nodes[i].name="test"+std::to_string(i);
    CHECK(!savedNodeIndex({},0,""));
    CHECK(savedNodeIndex(nodes,1,"")==1);
    CHECK(savedNodeIndex(nodes,SIZE_MAX,"")==0);
    CHECK(savedNodeIndex(nodes,0,"test2")==2);
    CHECK(!savedNodeIndex(nodes,3,"vanished"));
    nodes[0].name="test2";
    CHECK(savedNodeIndex(nodes,2,"test2")==2);
    CHECK(!savedNodeIndex(nodes,1,"test2"));
    nodes[0].name="test0";
    HttpClient client;
    const auto candidates=nodeCandidates(nodes,{5,10,15,1});
    CHECK((candidates==std::vector<size_t>{0,1,2}));
    CHECK((nodeCandidates(nodes,{-2,-1,10,-3})==std::vector<size_t>{2,0,1}));
    CHECK(nodeCandidates(nodes,{-4,-4,-3,-3}).empty());
    CHECK(nodeCandidates(nodes,{1}).empty());
    {
        NodeSelection test(client,nodes,candidates,true);
        NodeSelection::run(&test);
        CHECK(test.done&&test.winner&&test.selected==1&&test.sampleMs==225);
        CHECK(downloads==3&&checks==3&&tunnels==1);
    }
    CHECK(tunnels==0);
    {
        connected[1]=false;
        NodeSelection test(client,nodes,{1,0,3},true);
        NodeSelection::run(&test);
        CHECK(test.winner&&test.selected==0&&test.error.empty()); // rejected node skipped, TLS preferred
        CHECK(downloads==5&&checks==6&&tunnels==1);
    }
    {
        sampleTimes.fill(0);
        NodeSelection test(client,nodes,candidates,true);
        NodeSelection::run(&test);
        CHECK(test.winner&&test.selected==2&&test.sampleMs==0);
    }
    {
        const auto before=downloads;
        NodeSelection test(client,nodes,{2},false);
        NodeSelection::run(&test);
        CHECK(test.winner&&test.selected==2&&downloads==before);
    }
    {
        interrupt=true;
        NodeSelection test(client,nodes,candidates,true);
        NodeSelection::run(&test);
        CHECK(test.done&&test.cancel&&!test.winner&&tunnels==0);
    }
    {
        connected.fill(false);
        NodeSelection test(client,nodes,candidates,true);
        NodeSelection::run(&test);
        CHECK(!test.winner&&!test.error.empty()&&tunnels==0);
    }
    std::cout<<"nodes: bounded probes, throughput vs latency, trust, fallback, manual, cancel OK\n";
}
