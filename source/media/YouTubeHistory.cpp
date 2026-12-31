#include "okswitch/media/YouTubeHistory.hpp"
#include "okswitch/config/JsonStore.hpp"
#include <algorithm>
#include <cmath>

namespace okswitch::media {
namespace {
const auto historyPath=config::dataPath("youtube-history.json");
std::string field(json_t* row,const char* key){auto* value=json_object_get(row,key);return json_is_string(value)?json_string_value(value):"";}
bool save(const std::vector<YouTubeHistoryEntry>& items){
    auto* root=json_array();if(!root)return false;
    for(const auto& item:items){
        auto* row=json_pack("{s:s,s:s,s:s,s:s,s:f,s:f,s:I}",
            "id",item.id.c_str(),"title",item.title.c_str(),"channel",item.channel.c_str(),
            "thumbnail",item.thumbnail.c_str(),"position",item.positionSeconds,
            "duration",item.durationSeconds,"updated_at",(json_int_t)item.updatedAt);
        if(!row||json_array_append_new(root,row)!=0){json_decref(root);return false;}
    }
    const bool ok=config::saveJson(historyPath,root);
    json_decref(root);return ok;
}
}
bool YouTubeHistory::load(){
    items_.clear();
    auto* root=config::loadJson(historyPath,JSON_ARRAY,[](const json_t* rows){
        for(size_t i=0;i<json_array_size(rows);++i){
            const auto* row=json_array_get(rows,i);
            if(!json_string_length(json_object_get(row,"id"))||!json_string_length(json_object_get(row,"title"))
                ||!json_is_number(json_object_get(row,"position"))||!json_is_number(json_object_get(row,"duration")))return false;
        }
        return true;
    });
    readable_=root!=nullptr;
    if(!readable_)return false;
    for(size_t i=0;i<json_array_size(root);++i){
        auto* row=json_array_get(root,i);YouTubeHistoryEntry entry;
        entry.id=field(row,"id");entry.title=field(row,"title");entry.channel=field(row,"channel");
        entry.thumbnail=field(row,"thumbnail");entry.positionSeconds=json_number_value(json_object_get(row,"position"));
        entry.durationSeconds=json_number_value(json_object_get(row,"duration"));
        entry.updatedAt=json_integer_value(json_object_get(row,"updated_at"));
        if(!entry.id.empty()&&!entry.title.empty()&&std::isfinite(entry.positionSeconds)&&std::isfinite(entry.durationSeconds))items_.push_back(std::move(entry));
    }
    json_decref(root);
    std::stable_sort(items_.begin(),items_.end(),[](const auto& a,const auto& b){return a.updatedAt>b.updatedAt;});
    if(items_.size()>100)items_.resize(100);
    return true;
}
bool YouTubeHistory::record(const YouTubeHistoryEntry& entry){
    if(!readable_||entry.id.empty()||entry.title.empty()||!std::isfinite(entry.positionSeconds)||!std::isfinite(entry.durationSeconds))return false;
    auto next=items_;
    next.erase(std::remove_if(next.begin(),next.end(),[&](const auto& old){return old.id==entry.id;}),next.end());
    next.insert(next.begin(),entry);if(next.size()>100)next.resize(100);
    if(!save(next))return false;
    items_=std::move(next);return true;
}
const YouTubeHistoryEntry* YouTubeHistory::find(const std::string& id) const{
    auto it=std::find_if(items_.begin(),items_.end(),[&](const auto& entry){return entry.id==id;});
    return it==items_.end()?nullptr:&*it;
}
}
