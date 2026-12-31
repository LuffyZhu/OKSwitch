#pragma once

#include <jansson.h>
#include <string>

namespace okswitch::config {
inline std::string dataPath(const char* name) {
#ifdef __SWITCH__
    return std::string("sdmc:/switch/OKSwitch/") + name;
#else
    return name;
#endif
}
using Validator = bool (*)(const json_t*);
enum class BackupMode {
    Previous, // retain the last good generation, or seed one on first save
    Current,  // explicit removals must survive recovery
    None      // no retained duplicate for an account token
};

// Returns an owned document. Only a genuinely new file gets an empty value.
// Unreadable or damaged files without a usable backup return nullptr.
json_t* loadJson(const std::string& path, json_type type, Validator validate = nullptr,
                 bool* recovered = nullptr, bool* backupWarning = nullptr);
// The return value describes the primary commit. A separate warning reports
// backup failure without rolling back an already committed change in memory.
bool saveJson(const std::string& path, const json_t* document,
              BackupMode mode = BackupMode::Previous, bool* backupWarning = nullptr);

class Settings {
public:
    explicit Settings(std::string path);
    ~Settings();
    Settings(const Settings&) = delete;
    Settings& operator=(const Settings&) = delete;

    bool readable() const { return root_ != nullptr; }
    bool recovered() const { return recovered_; }
    bool backupWarning() const { return backupWarning_; }
    json_t* get(const char* key) const { return json_object_get(root_,key); }
    // Both calls take ownership of the supplied JSON, including on failure.
    bool set(const char* key, json_t* value);
    bool update(json_t* fields);
private:
    std::string path_;
    bool recovered_ = false, backupWarning_ = false;
    json_t* root_ = nullptr;
};
}
