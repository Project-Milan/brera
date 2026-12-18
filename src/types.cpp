#include "brera/types.hpp"

#include <array>
#include <utility>

namespace brera {

namespace {
// Matches the "type" strings the pack uses, paired with the enum.
constexpr std::array<std::pair<const char*, ControlType>, 20> kTypeTable{{
    {"button", ControlType::Button},
    {"custom", ControlType::Custom},
    {"dropdown", ControlType::Dropdown},
    {"edit_box", ControlType::EditBox},
    {"factory", ControlType::Factory},
    {"graph", ControlType::Graph},
    {"grid", ControlType::Grid},
    {"image", ControlType::Image},
    {"input_panel", ControlType::InputPanel},
    {"label", ControlType::Label},
    {"panel", ControlType::Panel},
    {"screen", ControlType::Screen},
    {"scrollbar_box", ControlType::ScrollbarBox},
    {"scroll_track", ControlType::ScrollTrack},
    {"scroll_view", ControlType::ScrollView},
    {"slider", ControlType::Slider},
    {"slider_box", ControlType::SliderBox},
    {"stack_panel", ControlType::StackPanel},
    {"toggle", ControlType::Toggle},
    {"panorama", ControlType::Panorama},
}};
} // namespace

ControlType controlTypeFromString(const std::string& s) {
    for (const auto& [name, type] : kTypeTable)
        if (s == name) return type;
    return ControlType::Unknown;
}

const char* controlTypeName(ControlType t) {
    for (const auto& [name, type] : kTypeTable)
        if (type == t) return name;
    return "unknown";
}

} // namespace brera
