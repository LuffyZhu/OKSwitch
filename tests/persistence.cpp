// Host regression test. All data lives in a new isolated temporary directory.
#include "okswitch/config/JsonStore.hpp"
#include "okswitch/net/ReleaseVersion.hpp"
#include "okswitch/media/PlaybackHistory.hpp"
#include "okswitch/media/YouTubeHistory.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
namespace fs = std::filesystem;
using namespace okswitch;
#define CHECK(expression) do { if(!(expression)) throw std::runtime_error(#expression); } while(false)

int main() {
    const auto original = fs::current_path();
    const auto sandbox = fs::temp_directory_path() / ("okswitch-test-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    CHECK(fs::create_directory(sandbox));
    fs::current_path(sandbox);
    try {
        using net::compareRelease;
        using net::ReleaseOrder;
        CHECK(compareRelease("1.1.9","1.1.10")==ReleaseOrder::Older);
        CHECK(compareRelease("1.1.10","1.1.9")==ReleaseOrder::Newer);
        CHECK(compareRelease("1.2.0","1.1.100")==ReleaseOrder::Newer);
        CHECK(compareRelease("1.10.1","2.0.0")==ReleaseOrder::Older);
        CHECK(compareRelease("1.1.10","1.1.10")==ReleaseOrder::Current);
        for(auto invalid : {"","v1.1.11","1.1.011","1.-1.6","3.2.","3","1..9","1.0.0-rc","3.2.1.1","1.1.4294967296"})
            CHECK(compareRelease(invalid,"1.1.10")==ReleaseOrder::Invalid);

        config::Settings settings("settings.json");
        CHECK(settings.readable() && !settings.recovered());
        CHECK(settings.update(json_pack("{s:s,s:i,s:s}","youtubeSubscriptionUrl","test-url",
            "youtubeSubscriptionIndex",5,"unknown","preserve")));
        CHECK(settings.set("autoPlayNext",json_false()));
        CHECK(!settings.set("liveFavorites",json_integer(12)));
        CHECK(json_is_false(settings.get("autoPlayNext")));
        fs::create_directory("settings.json.tmp");
        CHECK(settings.set("autoPlayNext",json_false())); // unchanged, no SD write
        CHECK(!settings.update(json_pack("{s:s,s:i}","youtubeSubscriptionUrl","new-url",
            "youtubeSubscriptionIndex",3)));
        CHECK(json_integer_value(settings.get("youtubeSubscriptionIndex"))==5);
        fs::remove("settings.json.tmp");
        CHECK(std::string(json_string_value(config::Settings("settings.json").get("youtubeSubscriptionUrl")))=="test-url");
        std::ofstream("settings.json") << "{";
        config::Settings recovered("settings.json");
        CHECK(recovered.recovered() && fs::exists("settings.json.damaged"));
        CHECK(json_integer_value(recovered.get("youtubeSubscriptionIndex"))==5);
        CHECK(std::string(json_string_value(recovered.get("unknown")))=="preserve");
        CHECK(recovered.set("autoPlayNext",json_true()));
        std::ofstream("settings.json") << "invalid";
        config::Settings twice("settings.json");
        CHECK(twice.recovered() && fs::file_size("settings.json.damaged")==1
            && fs::file_size("settings.json.damaged.1")==7);
        CHECK(twice.set("autoPlayNext",json_true()));
        fs::remove("settings.json");
        std::ofstream("settings.json.tmp") << "{";
        CHECK(config::Settings("settings.json").recovered());
        std::ofstream("invalid.json") << "[]";
        config::Settings invalid("invalid.json");
        CHECK(!invalid.readable() && !invalid.set("autoPlayNext",json_true()));
        CHECK(fs::file_size("invalid.json")==2);
        std::ofstream("first.json.tmp") << R"({"autoPlayNext":false})";
        CHECK(config::Settings("first.json").recovered());

        std::ofstream("incomplete.json.tmp") << "{";
        config::Settings first("incomplete.json");
        CHECK(first.readable() && fs::file_size("incomplete.json.tmp.damaged")==1);
        CHECK(first.set("autoPlayNext",json_false()));
        CHECK(fs::exists("incomplete.json.bak"));
        for(int i=0;i<2;++i) {
            std::ofstream("incomplete.json") << "{";
            config::Settings restored("incomplete.json");
            CHECK(restored.recovered() && !restored.backupWarning());
            CHECK(json_is_false(restored.get("autoPlayNext")));
        }
        CHECK(fs::exists("incomplete.json.damaged.1"));
        auto* token=json_pack("{s:s}","refresh_token","sample");
        CHECK(config::saveJson("session.json",token,config::BackupMode::None));
        CHECK(!fs::exists("session.json.bak"));
        CHECK(config::saveJson("session.json",token,config::BackupMode::None));
        json_decref(token);
        CHECK(!fs::exists("session.json.bak") && !fs::exists("session.json.tmp"));

        config::Settings routes("routes.json");
        CHECK(routes.update(json_pack("{s:s,s:s}","youtubeSubscriptionUrl","old-route","sourceUrl","old-source")));
        CHECK(routes.set("sourceUrl",json_string("new-source")));
        CHECK(routes.set("youtubeSubscriptionUrl",json_string("")));
        CHECK(!routes.backupWarning());
        std::ofstream("routes.json") << "{";
        config::Settings safe("routes.json");
        CHECK(safe.recovered() && json_is_string(safe.get("youtubeSubscriptionUrl")));
        CHECK(json_string_length(safe.get("youtubeSubscriptionUrl"))==0);
        CHECK(std::string(json_string_value(safe.get("sourceUrl")))=="new-source");
        CHECK(safe.set("showHuangguo",json_true()));
        CHECK(safe.set("showHuangguo",json_false()));
        std::ofstream("routes.json") << "bad";
        CHECK(json_is_false(config::Settings("routes.json").get("showHuangguo")));

        media::PlaybackHistory history;
        CHECK(history.load());
        media::PlaybackRecord entry;
        entry.item.title="剧集";entry.item.detailUrl="series";entry.fileId="episode";
        entry.positionSeconds=45.5;entry.durationSeconds=700;entry.episodeOrdinal=3;
        CHECK(history.recordProgress(entry));
        entry.positionSeconds=91;
        CHECK(history.recordProgress(entry));
        CHECK(history.load() && history.items().size()==1 && history.items().front().positionSeconds==91);
        std::ofstream("history.json") << "[{}]";
        CHECK(history.load() && history.items().front().positionSeconds==45.5);
        entry.item.detailUrl="okswitch:huangguo:test";
        CHECK(history.recordProgress(entry) && history.items().size()==1);
        CHECK(history.removeSeries("series") && history.load() && history.items().empty());
        std::ofstream("history.json") << "{";
        CHECK(history.load() && history.items().empty());
        entry.item.detailUrl="series";
        CHECK(history.recordProgress(entry));
        CHECK(history.remove("series","","episode"));
        std::ofstream("history.json") << "{";
        CHECK(history.load() && history.items().empty());
        CHECK(history.recordPreferences({"title","id",1,2,30,1}));
        fs::create_directory("playback-settings.json.tmp");
        CHECK(history.recordPreferences({"title","id",1,2,30,2}));
        CHECK(!history.recordPreferences({"title","id",3,2,30,3}));
        fs::remove("playback-settings.json.tmp");
        std::ofstream("playback-settings.json") << "bad";
        CHECK(history.load() && history.findPreferences("title","id"));
        CHECK(history.findPreferences("title","id")->introSkipSeconds==1);
        std::ofstream("playback-settings.json") << "bad";
        std::ofstream("playback-settings.json.bak") << "bad";
        CHECK(history.load() && !history.recordPreferences({"title","id",1,2,30,1}));
        CHECK(fs::file_size("playback-settings.json")==3);

        media::YouTubeHistory youtube;
        CHECK(youtube.load());
        CHECK(youtube.record({"video","test","channel","art",37,400,1}));
        CHECK(youtube.record({"video","test","channel","art",200,400,2}));
        CHECK(youtube.load() && youtube.items().size()==1 && youtube.find("video")->positionSeconds==200);
        fs::remove("youtube-history.json");
        CHECK(youtube.load() && youtube.find("video")->positionSeconds==37);
        std::ofstream("youtube-history.json") << "bad";
        CHECK(youtube.load() && youtube.find("video")->positionSeconds==37);
        std::ofstream("youtube-history.json") << "bad";
        std::ofstream("youtube-history.json.bak") << "bad";
        CHECK(!youtube.load() && !youtube.record({"other","title","channel","",8,20,3}));
        CHECK(fs::file_size("youtube-history.json")==3);
    } catch(const std::exception& error) {
        std::cerr << "FAIL " << error.what() << " in " << sandbox << '\n';
        return 1;
    }
    fs::current_path(original);
    fs::remove_all(sandbox);
    std::cout << "PASS versions, settings, rollback, recovery, cloud and YouTube resume, history exclusions\n";
}
