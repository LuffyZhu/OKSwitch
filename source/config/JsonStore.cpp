#include "okswitch/config/JsonStore.hpp"
#include <cerrno>
#include <cstdio>
#include <sys/stat.h>
#include <utility>

namespace okswitch::config {
namespace {
enum class FileState { Missing, Damaged, Unreadable, Valid };

FileState readFile(const std::string& path, json_type type, Validator validate, json_t*& out) {
    FILE* file = std::fopen(path.c_str(),"rb");
    if (!file) return errno == ENOENT ? FileState::Missing : FileState::Unreadable;
    json_error_t error{};
    json_t* value = json_loadf(file,JSON_REJECT_DUPLICATES,&error);
    const bool failed = std::ferror(file) != 0 || (!value && json_error_code(&error)==json_error_out_of_memory);
    if (std::fclose(file) != 0 || failed) {
        json_decref(value);
        return FileState::Unreadable;
    }
    if (!value || json_typeof(value) != type || (validate && !validate(value))) {
        json_decref(value);
        return FileState::Damaged;
    }
    out = value;
    return FileState::Valid;
}

// FAT rename fails if the destination exists. Never overwrite a previous
// damaged copy on filesystems where rename would silently replace it.
bool preserveDamaged(const std::string& source, std::string& preserved) {
    struct stat info{};
    for (int n=0; n<1000; ++n) {
        preserved = source + ".damaged";
        if (n) preserved += "." + std::to_string(n);
        if (stat(preserved.c_str(),&info)==0) continue;
        if (errno != ENOENT) return false;
        return std::rename(source.c_str(),preserved.c_str())==0;
    }
    return false;
}

bool writeDocument(const std::string& path,const json_t* document) {
    auto* file = std::fopen(path.c_str(),"wb");
    if (!file) return false;
    const bool written = json_dumpf(document,file,JSON_COMPACT) == 0
        && std::fflush(file) == 0 && !std::ferror(file);
    if (std::fclose(file) != 0 || !written) {
        std::remove(path.c_str());
        return false;
    }
    return true;
}

bool validSettings(const json_t* root) {
    for (const char* name : {"sourceUrl","youtubeProxy","youtubeSubscriptionUrl","youtubeSubscriptionName"}) {
        const auto* field = json_object_get(root,name);
        if (field && !json_is_string(field)) return false;
    }
    for (const char* name : {"autoPlayNext","showHuangguo"}) {
        const auto* field = json_object_get(root,name);
        if (field && !json_is_boolean(field)) return false;
    }
    const auto* index = json_object_get(root,"youtubeSubscriptionIndex");
    if (index && !json_is_integer(index)) return false;
    const auto* favorites = json_object_get(root,"liveFavorites");
    if (favorites && !json_is_array(favorites)) return false;
    for (size_t i=0; i<json_array_size(favorites); ++i)
        if (!json_is_string(json_array_get(favorites,i))) return false;
    return true;
}
}

json_t* loadJson(const std::string& path, json_type type, Validator validate, bool* recovered,
                 bool* backupWarning) {
    if (recovered) *recovered = false;
    if (backupWarning) *backupWarning = false;
    json_t* value = nullptr;
    const auto primary = readFile(path,type,validate,value);
    if (primary == FileState::Valid) return value;
    if (primary == FileState::Unreadable) return nullptr;

    const auto backup = path + ".bak";
    auto state = readFile(backup,type,validate,value);
    std::string from = backup;
    if (state == FileState::Missing && primary == FileState::Missing) {
        // Power loss during the very first save may leave only a temporary file.
        from = path + ".tmp";
        state = readFile(from,type,validate,value);
        if (state == FileState::Damaged) {
            // This was an interrupted first write. No saved generation
            // existed, so keep the fragment for diagnosis and allow a retry.
            std::string preserved;
            if (!preserveDamaged(from,preserved)) return nullptr;
            state = FileState::Missing;
        }
        if (state == FileState::Missing)
            return type == JSON_OBJECT ? json_object() : json_array();
    }
    if (state != FileState::Valid) return nullptr;

    const bool damaged = primary == FileState::Damaged;
    std::string preserved;
    if (damaged && !preserveDamaged(path,preserved)) {
        json_decref(value);
        return nullptr;
    }
    if (std::rename(from.c_str(),path.c_str()) != 0) {
        if (damaged) std::rename(preserved.c_str(),path.c_str());
        json_decref(value);
        return nullptr;
    }
    // The rename consumed the only good copy. Replenish it even if the user
    // never changes this file again. No extra writes for an ordinary load.
    if (!writeDocument(backup,value) && backupWarning) *backupWarning = true;
    if (recovered) *recovered = true;
    return value;
}

bool saveJson(const std::string& path, const json_t* document, BackupMode mode, bool* backupWarning) {
    if (!document) return false;
#ifdef __SWITCH__
    if (mkdir("sdmc:/switch",0777) != 0 && errno != EEXIST) return false;
    if (mkdir("sdmc:/switch/OKSwitch",0777) != 0 && errno != EEXIST) return false;
#endif
    const auto temp = path + ".tmp", backup = path + ".bak";
    if (!writeDocument(temp,document)) return false;
    // FAT cannot replace a destination in-place. Keep a complete previous
    // generation, including while the primary name is temporarily absent.
    struct stat info{};
    const bool previous = stat(path.c_str(),&info) == 0;
    if ((!previous && errno != ENOENT) ||
        (previous && ((std::remove(backup.c_str()) != 0 && errno != ENOENT) ||
                      std::rename(path.c_str(),backup.c_str()) != 0))) {
        std::remove(temp.c_str());
        return false;
    }
    if (std::rename(temp.c_str(),path.c_str()) == 0) {
        bool warning = false;
        if (!previous || mode != BackupMode::Previous) {
            // Only retire a backup once the new primary exists. A failed
            // second write can never turn a successful commit into a retry.
            if (std::remove(backup.c_str()) != 0 && errno != ENOENT) warning = true;
            else if (mode != BackupMode::None && !writeDocument(backup,document)) warning = true;
        }
        if (backupWarning) *backupWarning = warning;
        return true;
    }
    if (previous) std::rename(backup.c_str(),path.c_str());
    std::remove(temp.c_str());
    return false;
}

Settings::Settings(std::string path) : path_(std::move(path)) {
    root_ = loadJson(path_,JSON_OBJECT,validSettings,&recovered_,&backupWarning_);
}
Settings::~Settings() { json_decref(root_); }
bool Settings::set(const char* key, json_t* value) {
    if (!value) return false;
    auto* fields = json_object();
    if (!fields) { json_decref(value); return false; }
    if (json_object_set_new(fields,key,value) != 0) {
        json_decref(fields);
        return false;
    }
    return update(fields);
}
bool Settings::update(json_t* fields) {
    auto* next = root_ ? json_copy(root_) : nullptr;
    const bool valid = next && json_is_object(fields) && json_object_update(next,fields)==0
        && validSettings(next);
    json_decref(fields);
    if (valid && json_equal(next,root_)) {
        json_decref(next);
        return true;
    }
    if (!valid) {
        json_decref(next);
        return false;
    }
    auto mode = BackupMode::Previous;
    // Recovery must not reconnect to retired addresses, restore removed
    // favorites, or re-enable a page that the user chose to hide.
    for (const auto* field : {"sourceUrl","youtubeProxy","youtubeSubscriptionUrl",
                              "showHuangguo","liveFavorites"}) {
        const auto* updated = json_object_get(next,field);
        if (updated && !json_equal(json_object_get(root_,field),updated)) {
            mode = BackupMode::Current;
            break;
        }
    }
    if (!saveJson(path_,next,mode,&backupWarning_)) {
        json_decref(next);
        return false;
    }
    json_decref(root_);
    root_ = next;
    return true;
}
}
