#include "okswitch/media/SearchIndex.hpp"
#include <algorithm>
#include <cctype>
#include <string_view>
#include <unordered_map>

namespace okswitch::media {
std::string searchKey(std::string value) {
    value.erase(std::remove_if(value.begin(),value.end(),[](unsigned char c) {
        return c<128 && (std::isspace(c) || std::ispunct(c));
    }),value.end());
    std::transform(value.begin(),value.end(),value.begin(),[](unsigned char c) {
        return static_cast<char>(c<128 ? std::tolower(c) : c);
    });
    return value;
}

namespace {
int score(const std::string& title, const std::string& key) {
    const auto text=searchKey(title);
    if(text==key)return 1000;
    if(text.rfind(key,0)==0)return 800;
    if(text.find(key)!=std::string::npos)return 600;
    size_t p=0;
    for(char c:text)if(p<key.size()&&c==key[p])++p;
    return p==key.size() ? 400-static_cast<int>(text.size()-key.size()) : 0;
}
}

int searchScore(const std::string& title, const std::string& keyword) {
    return score(title,searchKey(keyword));
}

void SearchIndex::reset() {
    initialized_=false;
    scores_.clear();
    order_.clear();
    sources_.clear();
    visible_.clear();
}

bool SearchIndex::refresh(const std::vector<SourceDefinition>& sources,
                          const std::vector<SearchResult>& items, const std::string& keyword,
                          bool showDrama, int& sourceFilter) {
    if(keyword_!=keyword || items.size()<order_.size())reset();
    const auto previous=order_.size();
    if(!initialized_){
        keyword_=keyword;
        key_=searchKey(keyword);
    }
    const bool changed=!initialized_ || previous!=items.size() || showDrama!=showDrama_
        || sources.size()!=sourceCount_;
    if(!changed && sourceFilter==filter_)return false;
    if(previous<items.size()){
        scores_.reserve(items.size());
        order_.reserve(items.size());
        for(size_t i=previous;i<items.size();++i){
            scores_.push_back(score(items[i].title,key_));
            order_.push_back(i);
        }
        const auto better=[&](size_t a,size_t b){return scores_[a]>scores_[b];};
        const auto batch=order_.begin()+previous;
        std::stable_sort(batch,order_.end(),better);
        if(previous)std::inplace_merge(order_.begin(),batch,order_.end(),better);
    }
    if(changed){
        sources_.clear();
        std::unordered_map<std::string_view,size_t> indices;
        std::vector<size_t> counts(sources.size());
        for(size_t i=0;i<sources.size();++i){
            if(!showDrama && sources[i].api.find("HuangGuo")!=std::string::npos)continue;
            sources_.push_back(i);
            indices.emplace(sources[i].name,i);
        }
        for(const auto& item:items){
            auto entry=indices.find(item.sourceName);
            if(entry!=indices.end())++counts[entry->second];
        }
        const auto rank=[&](size_t i){
            if(sources[i].api.find("GuaZi")!=std::string::npos)return 1;
            return counts[i]>0?0:2;
        };
        std::stable_sort(sources_.begin(),sources_.end(),[&](size_t a,size_t b){
            const auto left=rank(a),right=rank(b);
            return left==right ? counts[a]>counts[b] : left<right;
        });
        showDrama_=showDrama;
        sourceCount_=sources.size();
        initialized_=true;
    }
    if(sourceFilter<0 || std::find(sources_.begin(),sources_.end(),static_cast<size_t>(sourceFilter))==sources_.end())
        sourceFilter=-1;
    filter_=sourceFilter;
    visible_.clear();
    for(const auto i:order_){
        if(!showDrama && (items[i].sourceName=="黄果短剧" || items[i].detailUrl.rfind("okswitch:huangguo:",0)==0))continue;
        if(filter_<0 || items[i].sourceName==sources[filter_].name)visible_.push_back(i);
    }
    return true;
}
}
