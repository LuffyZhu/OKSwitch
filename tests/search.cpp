#include "okswitch/media/SearchIndex.hpp"
#include <algorithm>
#include <iostream>
#include <numeric>
#include <stdexcept>
using namespace okswitch::media;
#define CHECK(expr) do { if(!(expr)) throw std::runtime_error(#expr); } while(false)

int main(){
    SearchIndex index;
    int filter=-1;
    std::vector<SourceDefinition> sources={
        {"empty","","","normal"},{"A","","","normal"},{"B","","","normal"},
        {"瓜子","","","GuaZi"},{"黄果短剧","","","HuangGuo"}
    };
    const std::string keyword="Test 剧";
    std::vector<SearchResult> items={{"A","开头 Test剧"},{"B","Test剧 2"},{"B","test-剧"},
        {"黄果短剧","Test剧"},{ "瓜子","其他"}};
    CHECK(index.refresh(sources,items,keyword,false,filter));
    CHECK(index.sources()==std::vector<size_t>({2,1,3,0}));
    CHECK(index.visible()==std::vector<size_t>({2,1,0,4}));
    CHECK(!index.refresh(sources,items,keyword,false,filter));
    filter=4; // a previously selected source has since been hidden
    CHECK(index.refresh(sources,items,keyword,false,filter)&&filter==-1);
    filter=1;
    CHECK(index.refresh(sources,items,keyword,false,filter));
    CHECK(index.visible()==std::vector<size_t>({0}));
    items.push_back({"A","TEST剧"});
    CHECK(index.refresh(sources,items,keyword,false,filter));
    CHECK(index.visible()==std::vector<size_t>({5,0}));
    filter=-1;
    CHECK(index.refresh(sources,items,keyword,true,filter));
    CHECK(index.sources().size()==5 && index.visible()==std::vector<size_t>({2,3,5,1,0,4}));
    filter=999;
    sources.resize(2);
    CHECK(index.refresh(sources,items,keyword,true,filter) && filter==-1);
    items.clear();sources.clear();
    CHECK(index.refresh(sources,items,keyword,true,filter));
    CHECK(index.visible().empty()&&index.sources().empty());

    for(int i=0;i<64;++i)sources.push_back({std::to_string(i),"","","normal"});
    for(int i=0;i<20;++i){
        for(int j=0;j<40;++j){
            std::string title=j%3==0?keyword:j%5==0?"前缀 "+keyword:"Test "+std::to_string(i)+" 剧";
            items.push_back({std::to_string((i*40+j)%64),std::move(title)});
        }
        CHECK(index.refresh(sources,items,keyword,true,filter));
        std::vector<size_t> expected(items.size());
        std::iota(expected.begin(),expected.end(),0);
        std::vector<int> scores;
        for(const auto& item:items)scores.push_back(searchScore(item.title,keyword));
        std::stable_sort(expected.begin(),expected.end(),[&](size_t a,size_t b){return scores[a]>scores[b];});
        CHECK(expected==index.visible());
    }
    for(int frame=0;frame<1000;++frame)
        CHECK(!index.refresh(sources,items,keyword,true,filter));
    index.reset();
    items[0].title="No match";
    CHECK(index.refresh(sources,items,keyword,true,filter)&&index.visible().front()!=0);
    std::cout<<"search: hidden sources, invalid selection, 20 batches, 800 hits and 1000 unchanged frames OK\n";
}
