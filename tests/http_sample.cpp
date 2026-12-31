#include "okswitch/net/HttpClient.hpp"
#include <iostream>
#include <stdexcept>
using namespace okswitch::net;
#define CHECK(expr) do { if(!(expr)) throw std::runtime_error(#expr); } while(false)

int main(int argc,char** argv){
    CHECK(argc==2);
    CHECK(curl_global_init(CURL_GLOBAL_DEFAULT)==0);
    HttpClient client;
    HttpRequest request;
    const std::string host="http://127.0.0.1:"+std::to_string(std::stoi(argv[1]));
    request.maxResponseBytes=128*1024;
    request.url=host+"/large";
    auto response=client.get(request);
    CHECK(!response.succeeded&&response.body.size()<=request.maxResponseBytes);
    request.samplePrefix=true;request.closeConnection=true;request.followRedirects=false;
    for(const auto& path:{"/large","/exact"}){
        request.url=host+path;
        response=client.get(request);
        CHECK(response.succeeded&&response.statusCode==200&&response.body==std::string(128*1024,'s'));
        CHECK(response.elapsedMs>=response.firstByteMs+35);
    }
    request.url=host+"/deny";
    response=client.get(request);CHECK(!response.succeeded&&response.statusCode==403);
    request.url=host+"/redirect";
    response=client.get(request);CHECK(!response.succeeded&&response.statusCode==302);
    request.url=host+"/short";
    response=client.get(request);CHECK(response.succeeded&&response.body=="small");
    client.shutdown();curl_global_cleanup();
    std::cout<<"http sample: byte cap, timing, error/redirect and normal requests OK\n";
}
