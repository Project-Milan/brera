// JSON-UI document registry. Loads one or more resource packs' UI content:
//   ui/_ui_defs.json         — the list of UI files in the pack
//   ui/<file>.json           — each file: a "namespace" plus named control defs
//   ui/_global_variables.json — shared "$name": value map (usually in the base pack)
// and indexes every control def by its fully-qualified name ("namespace.name"). This is
// the raw, UNRESOLVED layer: `@`-inheritance and `$variables` are applied later by
// UiResolver.
#pragma once
#include "brera/pack_source.hpp"

#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace brera {

// A raw control definition as written in a pack, before resolution.
struct RawDef {
    std::string ns;          // namespace it was defined in
    std::string name;        // local name (before '@')
    std::string parentRef;   // "" or the "namespace.name" this inherits from (after '@')
    nlohmann::json body;      // the def's JSON object (its overrides relative to parentRef)
};

class UiDocument {
public:
    // Loads a pack's ui/_ui_defs.json, every file it lists, and ui/_global_variables.json
    // (if present), merging into this document's registry. Call once per pack (the
    // top pack, then the base pack). Later packs override same-named entries. Returns the number of
    // control defs added. Files that fail to parse are counted in `parseErrors`.
    int addPack(const PackSource& pack);

    // A resource pack layered over the packs already added, as the game layers them: the pack's
    // file at the same path as one already loaded (ui/hud_screen.json) merges into it, along with
    // the files its own _ui_defs.json adds. A merged file may omit its namespace (it keeps the
    // original's). An element it redefines without "@parent" overrides only the properties it
    // gives, and its "modifications" edit the original's arrays (controls, bindings, ...:
    // insert_back / insert_front / insert_after / insert_before, remove, replace, move_*, swap);
    // with "@parent" it replaces the element. Returns the number of elements added or changed.
    int layerPack(const PackSource& pack);

    // Fully-qualified lookup ("namespace.name"). Returns nullptr if absent.
    const RawDef* find(const std::string& qualified) const;

    // The merged global-variable scope ("$name" → value), with the leading '$' stripped
    // from keys.
    const std::map<std::string, nlohmann::json>& globals() const { return mGlobals; }
    // Set an engine-provided global ("name" without '$'; the platform
    // variables), replacing any pack value. Screens resolved earlier keep the old value.
    void setGlobal(const std::string& name, nlohmann::json value) { mGlobals[name] = std::move(value); }

    const std::map<std::string, RawDef>& defs() const { return mDefs; }
    const std::vector<std::string>& parseErrors() const { return mParseErrors; }
    // Files listed in a pack's _ui_defs.json but not present on disk. Benign: a pack's
    // list may reference screens that ship in the pack beneath it.
    const std::vector<std::string>& missingFiles() const { return mMissingFiles; }

private:
    void loadFile(const PackSource& pack, const std::string& rel, bool merge = false);

    std::vector<std::string> mFiles;                     // every ui file loaded, in order
    size_t mMergedCount = 0;
    std::map<std::string, std::string> mFileNamespaces; // file → its namespace

    std::map<std::string, RawDef> mDefs;            // "ns.name" → raw def
    std::map<std::string, nlohmann::json> mGlobals; // "name" (no '$') → value
    std::vector<std::string> mParseErrors;
    std::vector<std::string> mMissingFiles;
};

} // namespace brera
