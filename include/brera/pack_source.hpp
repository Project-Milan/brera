// Where the UI reads a pack's files from: its screen definitions, fonts and animation assets.
// The host implements it over whatever holds its packs (a directory, an archive, memory).
#pragma once
#include <nlohmann/json.hpp>

#include <string>
#include <vector>

namespace brera {

class PackSource {
public:
    virtual ~PackSource() = default;

    // What to call the pack in a message (its directory, its name).
    virtual std::string label() const = 0;
    // Paths are relative to the pack's root ("ui/_ui_defs.json").
    virtual bool exists(const std::string& rel) const = 0;
    // The file's bytes. Throws std::runtime_error when it cannot be read.
    virtual std::string readText(const std::string& rel) const = 0;
    // Relative paths of the files under `subdir` whose name ends with `ext`, subdirectories included.
    virtual std::vector<std::string> list(const std::string& subdir, const std::string& ext) const = 0;

    // The file parsed as JSON, comments allowed. Throws when it cannot be read or parsed.
    nlohmann::json readJson(const std::string& rel) const {
        return nlohmann::json::parse(readText(rel), nullptr, /*allow_exceptions=*/true, /*ignore_comments=*/true);
    }
};

} // namespace brera
