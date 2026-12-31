#pragma once
#include <array>
#include <charconv>
#include <string_view>

namespace okswitch::net {
enum class ReleaseOrder { Invalid, Older, Current, Newer };
inline ReleaseOrder compareRelease(std::string_view remote,std::string_view installed){
    using Parts=std::array<unsigned,3>;
    auto parse=[](std::string_view version,Parts& parts){
        if(version.empty())return false;
        const auto* cursor=version.data();
        const auto* end=cursor+version.size();
        for(size_t n=0;n<parts.size();++n){
            if(n&& (cursor==end||*cursor++!='.'))return false;
            const auto value=std::from_chars(cursor,end,parts[n]);
            if(value.ec!=std::errc()||(value.ptr-cursor>1&&*cursor=='0'))return false;
            cursor=value.ptr;
        }
        return cursor==end;
    };
    Parts next{},current{};
    if(!parse(remote,next)||!parse(installed,current))return ReleaseOrder::Invalid;
    if(next==current)return ReleaseOrder::Current;
    return next>current?ReleaseOrder::Newer:ReleaseOrder::Older;
}
}
