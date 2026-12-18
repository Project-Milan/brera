#include "brera/document.hpp"

#include "brera/text_format.hpp"

#include <algorithm>
#include <string_view>

namespace brera {

using nlohmann::json;

// Qualifies a parent reference against the current namespace. In JSON-UI a reference with
// no '.' means a control in the same file/namespace; a '$var' ref is resolved later.
static std::string qualifyRef(const std::string& parentRef, const std::string& ns) {
    if (parentRef.empty() || parentRef[0] == '$') return parentRef;
    if (parentRef.find('.') != std::string::npos) return parentRef;
    return ns + "." + parentRef;
}

// Splits a control-def key "name" or "name@parent" into (name, parentRef), qualifying a
// bare parentRef against `ns`.
static void splitKey(const std::string& key, const std::string& ns, std::string& name, std::string& parentRef) {
    auto at = key.find('@');
    if (at == std::string::npos) {
        name = key;
        parentRef.clear();
    } else {
        name = key.substr(0, at);
        parentRef = qualifyRef(key.substr(at + 1), ns);
    }
}

// The § colours come from the globals ($7_color_format, $material_iron_color, ...), so a pack can
// restyle them; an [r, g, b] value replaces the code's colour.
static void applyFormatColors(const std::map<std::string, json>& globals) {
    for (char code : std::string_view("0123456789abcdefghijmnpqrstuv")) {
        const char* var = formatColorVariable(code);
        if (!var) continue;
        auto it = globals.find(var);
        if (it == globals.end() || !it->second.is_array() || it->second.size() < 3) continue;
        const json& v = it->second;
        if (!v[0].is_number() || !v[1].is_number() || !v[2].is_number()) continue;
        setFormatCodeColor(code, {v[0].get<float>(), v[1].get<float>(), v[2].get<float>(), 1.0f});
    }
}

// Recursively rewrites every "name@parent" KEY in a def body so a bare `parent` is
// qualified to `ns`. Baking namespace context in before inheritance-flattening is what
// makes a template's internal sibling refs resolve in the template's own namespace.
static nlohmann::json qualifyBodyRefs(const nlohmann::json& v, const std::string& ns) {
    using nlohmann::json;
    if (v.is_object()) {
        json o = json::object();
        for (auto it = v.begin(); it != v.end(); ++it) {
            std::string key = it.key();
            auto at = key.find('@');
            if (at != std::string::npos) key = key.substr(0, at) + "@" + qualifyRef(key.substr(at + 1), ns);
            o[key] = qualifyBodyRefs(it.value(), ns);
        }
        return o;
    }
    if (v.is_array()) {
        json a = json::array();
        for (const auto& e : v) a.push_back(qualifyBodyRefs(e, ns));
        return a;
    }
    return v;
}

// Whether an array entry is the one a modification names: a control ({"name@parent": {...}})
// by `control_name` (its name, or name@parent as written), else any entry by `where` (every key
// given matches).
static bool modMatches(const json& entry, const json& mod, const char* nameKey = "control_name",
                       const char* whereKey = "where") {
    if (mod.contains(nameKey) && mod[nameKey].is_string()) {
        if (!entry.is_object() || entry.size() != 1) return false;
        const std::string want = mod[nameKey].get<std::string>();
        const std::string key = entry.begin().key();
        return key == want || key.substr(0, key.find('@')) == want.substr(0, want.find('@'));
    }
    if (mod.contains(whereKey) && mod[whereKey].is_object()) {
        if (!entry.is_object()) return false;
        for (auto it = mod[whereKey].begin(); it != mod[whereKey].end(); ++it) {
            auto e = entry.find(it.key());
            if (e == entry.end() || *e != it.value()) return false;
        }
        return true;
    }
    return false;
}

// One "modifications" entry applied to an element body's array.
static void applyModification(json& body, const json& mod, const std::string& ns) {
    if (!mod.is_object() || !mod.contains("array_name") || !mod["array_name"].is_string()) return;
    json& arr = body[mod["array_name"].get<std::string>()];
    if (!arr.is_array()) arr = json::array();
    const std::string op = mod.value("operation", std::string());
    std::vector<json> values;
    if (mod.contains("value")) {
        const json v = qualifyBodyRefs(mod["value"], ns);
        if (v.is_array()) values.assign(v.begin(), v.end());
        else values.push_back(v);
    }
    auto indexOf = [&](const json& m, const char* nameKey, const char* whereKey) -> int {
        for (size_t i = 0; i < arr.size(); ++i)
            if (modMatches(arr[i], m, nameKey, whereKey)) return static_cast<int>(i);
        return -1;
    };
    const int at = indexOf(mod, "control_name", "where");
    if (op == "insert_back") {
        for (json& v : values) arr.push_back(std::move(v));
    } else if (op == "insert_front") {
        for (size_t i = 0; i < values.size(); ++i) arr.insert(arr.begin() + static_cast<std::ptrdiff_t>(i), values[i]);
    } else if (op == "insert_after" || op == "insert_before") {
        if (at < 0) return;
        const int pos = at + (op == "insert_after" ? 1 : 0);
        for (size_t i = 0; i < values.size(); ++i)
            arr.insert(arr.begin() + pos + static_cast<std::ptrdiff_t>(i), values[i]);
    } else if (op == "remove") {
        if (at >= 0) arr.erase(arr.begin() + at);
    } else if (op == "replace") {
        if (at >= 0 && !values.empty()) arr[static_cast<size_t>(at)] = values.front();
    } else if (op.starts_with("move_")) {
        if (at < 0) return;
        json moved = arr[static_cast<size_t>(at)];
        arr.erase(arr.begin() + at);
        if (op == "move_back") arr.push_back(std::move(moved));
        else if (op == "move_front") arr.insert(arr.begin(), std::move(moved));
        else { // move_after / move_before: next to target_control_name
            const int t = indexOf(mod, "target_control_name", "target");
            if (t < 0) arr.insert(arr.begin() + std::min<int>(at, static_cast<int>(arr.size())), std::move(moved));
            else arr.insert(arr.begin() + t + (op == "move_after" ? 1 : 0), std::move(moved));
        }
    } else if (op == "swap") {
        const int t = indexOf(mod, "target_control_name", "target");
        if (at >= 0 && t >= 0) std::swap(arr[static_cast<size_t>(at)], arr[static_cast<size_t>(t)]);
    }
}

int UiDocument::layerPack(const PackSource& pack) {
    int changed = 0;
    if (pack.exists("ui/_global_variables.json")) {
        try {
            json gv = pack.readJson("ui/_global_variables.json");
            if (gv.is_object())
                for (auto it = gv.begin(); it != gv.end(); ++it) {
                    std::string key = it.key();
                    if (!key.empty() && key[0] == '$') key.erase(0, 1);
                    mGlobals[key] = it.value();
                }
        } catch (const std::exception& e) {
            mParseErrors.push_back(std::string("ui/_global_variables.json: ") + e.what());
        }
        applyFormatColors(mGlobals);
    }
    std::vector<std::string> files = mFiles;
    if (pack.exists("ui/_ui_defs.json")) {
        try {
            json defs = pack.readJson("ui/_ui_defs.json");
            const json* list = defs.is_object() && defs.contains("ui_defs") ? &defs["ui_defs"]
                               : defs.is_array()                            ? &defs
                                                                            : nullptr;
            if (list && list->is_array())
                for (const json& f : *list)
                    if (f.is_string() && std::find(files.begin(), files.end(), f.get<std::string>()) == files.end())
                        files.push_back(f.get<std::string>());
        } catch (const std::exception& e) {
            mParseErrors.push_back(std::string("ui/_ui_defs.json: ") + e.what());
        }
    }
    const size_t before = mMergedCount;
    for (const std::string& rel : files)
        if (pack.exists(rel)) loadFile(pack, rel, true);
    changed = static_cast<int>(mMergedCount - before);
    return changed;
}

void UiDocument::loadFile(const PackSource& pack, const std::string& rel, bool merge) {
    // A pack's _ui_defs.json may list files that live in a sibling pack (a pack may list
    // screens that ship in the pack beneath it). Absent ≠ malformed.
    if (!pack.exists(rel)) {
        mMissingFiles.push_back(rel);
        return;
    }
    json doc;
    try {
        doc = pack.readJson(rel);
    } catch (const std::exception& e) {
        mParseErrors.push_back(rel + ": " + e.what());
        return;
    }
    if (!doc.is_object()) {
        mParseErrors.push_back(rel + ": top-level is not an object");
        return;
    }
    auto nsIt = doc.find("namespace");
    std::string ns;
    if (nsIt != doc.end() && nsIt->is_string()) ns = nsIt->get<std::string>();
    else if (merge && mFileNamespaces.contains(rel)) ns = mFileNamespaces[rel]; // a merged file keeps the original's
    if (ns.empty()) {
        mParseErrors.push_back(rel + ": missing string \"namespace\"");
        return;
    }
    if (!mFileNamespaces.contains(rel)) {
        mFileNamespaces[rel] = ns;
        mFiles.push_back(rel);
    }

    for (auto it = doc.begin(); it != doc.end(); ++it) {
        if (it.key() == "namespace") continue;
        if (!it.value().is_object()) continue; // control defs are objects
        RawDef d;
        d.ns = ns;
        splitKey(it.key(), ns, d.name, d.parentRef);
        d.body = qualifyBodyRefs(it.value(), ns);
        auto existing = mDefs.find(ns + "." + d.name);
        if (merge && existing != mDefs.end() && it.key().find('@') == std::string::npos) {
            // A redefinition without a parent: its properties over the original's, its
            // modifications applied to the original's arrays.
            json& body = existing->second.body;
            for (auto p = d.body.begin(); p != d.body.end(); ++p)
                if (p.key() != "modifications") body[p.key()] = p.value();
            if (d.body.contains("modifications") && d.body["modifications"].is_array())
                for (const json& m : d.body["modifications"]) applyModification(body, m, ns);
            ++mMergedCount;
            continue;
        }
        if (merge) ++mMergedCount;
        mDefs[ns + "." + d.name] = std::move(d); // later packs/files override
    }
}

int UiDocument::addPack(const PackSource& pack) {
    const size_t before = mDefs.size();

    // Global variables (optional).
    if (pack.exists("ui/_global_variables.json")) {
        try {
            json gv = pack.readJson("ui/_global_variables.json");
            if (gv.is_object()) {
                for (auto it = gv.begin(); it != gv.end(); ++it) {
                    std::string key = it.key();
                    if (!key.empty() && key[0] == '$') key.erase(0, 1);
                    mGlobals[key] = it.value();
                }
            }
        } catch (const std::exception& e) {
            mParseErrors.push_back(std::string("ui/_global_variables.json: ") + e.what());
        }
        applyFormatColors(mGlobals);
    }

    // The file list.
    if (!pack.exists("ui/_ui_defs.json")) {
        mParseErrors.push_back("ui/_ui_defs.json: not found in pack " + pack.label());
        return 0;
    }
    try {
        json defs = pack.readJson("ui/_ui_defs.json");
        const json* list = nullptr;
        if (defs.is_object() && defs.contains("ui_defs")) list = &defs.at("ui_defs");
        else if (defs.is_array()) list = &defs;
        if (list && list->is_array()) {
            for (const auto& f : *list) {
                if (f.is_string()) loadFile(pack, f.get<std::string>());
            }
        }
    } catch (const std::exception& e) {
        mParseErrors.push_back(std::string("ui/_ui_defs.json: ") + e.what());
    }

    return static_cast<int>(mDefs.size() - before);
}

const RawDef* UiDocument::find(const std::string& qualified) const {
    auto it = mDefs.find(qualified);
    return it == mDefs.end() ? nullptr : &it->second;
}

} // namespace brera
