// JSON-UI property bag. The runtime key→value store that backs data binding:
// game state is pushed in as "#name" → value, controls read it, and control render
// properties ("#visible", "#text", …) are written back. A value map plus a monotonically
// increasing change-version so consumers can tell when something changed. Values are
// nlohmann::json, matching the rest of the UI layer.
#pragma once
#include <cstdint>
#include <map>
#include <nlohmann/json.hpp>
#include <string>

namespace brera {

class PropertyBag {
public:
    using Value = nlohmann::json;

    bool has(const std::string& key) const { return mValues.contains(key); }

    // Returns the stored value or nullptr if absent.
    const Value* get(const std::string& key) const {
        auto it = mValues.find(key);
        return it == mValues.end() ? nullptr : &it->second;
    }

    // Returns the stored value or `fallback` if absent.
    Value getOr(const std::string& key, Value fallback) const {
        auto it = mValues.find(key);
        return it == mValues.end() ? std::move(fallback) : it->second;
    }

    // Sets a value; bumps the change version only if the value actually changed (so
    // unchanged re-pushes don't mark the bag dirty), mirroring the engine's change-version.
    void set(const std::string& key, Value v) {
        auto it = mValues.find(key);
        if (it == mValues.end()) {
            mValues.emplace(key, std::move(v));
            ++mChangeVersion;
        } else if (it->second != v) {
            it->second = std::move(v);
            ++mChangeVersion;
        }
    }

    void clear() {
        if (!mValues.empty()) ++mChangeVersion;
        mValues.clear();
    }

    std::uint64_t changeVersion() const { return mChangeVersion; }
    // Same values (the change version aside).
    bool operator==(const PropertyBag& o) const { return mValues == o.mValues; }
    const std::map<std::string, Value>& values() const { return mValues; }

private:
    std::map<std::string, Value> mValues;
    std::uint64_t mChangeVersion = 0;
};

} // namespace brera
