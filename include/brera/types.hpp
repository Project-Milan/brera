// JSON-UI core types. A `UIResolvedDef` is one node of a screen's control
// tree after `@`-inheritance and `$variable` substitution have been applied — the
// renderer-agnostic equivalent of the engine's resolved definition.
// The control-type enum keeps the format's numbering (0..19).
#pragma once
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace brera {

// The order is the format's.
enum class ControlType {
    Button = 0,
    Custom = 1,
    Dropdown = 2,
    EditBox = 3,
    Factory = 4,
    Graph = 5,
    Grid = 6,
    Image = 7,
    InputPanel = 8,
    Label = 9,
    Panel = 10,
    Screen = 11,
    ScrollbarBox = 12,
    ScrollTrack = 13,
    ScrollView = 14,
    Slider = 15,
    SliderBox = 16,
    StackPanel = 17,
    Toggle = 18,
    Panorama = 19,
    Unknown = 20,
};

// Maps a JSON-UI "type" string to the enum. Unknown strings → ControlType::Unknown.
ControlType controlTypeFromString(const std::string& s);
const char* controlTypeName(ControlType t);

// One node of a resolved control tree. `props` holds every property except `type`,
// `controls`, `bindings`, and the `$`-variable/`ignored` directives (those are consumed
// during resolution). `bindings` is the raw bindings array (null if none) — parsed into
// typed bindings when the control is built. `children` are the resolved sub-controls.
struct UIResolvedDef {
    std::string name;             // local control name (the part before '@')
    ControlType type = ControlType::Unknown;
    std::string typeName;         // raw "type" string as written in the pack
    nlohmann::json props;         // object of remaining properties (variable-substituted)
    nlohmann::json bindings;      // array or null
    std::vector<UIResolvedDef> children;
    // Grids only: the variable scope at this control, which its `grid_item_template` is instantiated
    // in — the engine builds grid items in the grid's context, so variables the grid sets (e.g. the
    // inventory's $stack_count_offset / $item_size) reach every item.
    std::shared_ptr<const std::map<std::string, nlohmann::json>> scope;

    bool has(const std::string& key) const { return props.contains(key); }
};

} // namespace brera
