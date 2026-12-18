#include "brera/text_format.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <utility>

namespace brera {

namespace {

bool isCodeAt(const std::string& s, size_t i) { // "§x": § is C2 A7 in UTF-8
    return i + 2 < s.size() && static_cast<uint8_t>(s[i]) == 0xC2 && static_cast<uint8_t>(s[i + 1]) == 0xA7;
}

struct CodeColor {
    char code;
    uint32_t rgb;
    const char* variable;
};

// The built-in colours, until the UI's globals replace them (the stock packs' globals do, with
// slightly different material shades).
CodeColor kColors[] = {{'0', 0x000000, "0_color_format"},
                       {'1', 0x0000AA, "1_color_format"},
                       {'2', 0x00AA00, "2_color_format"},
                       {'3', 0x00AAAA, "3_color_format"},
                       {'4', 0xAA0000, "4_color_format"},
                       {'5', 0xAA00AA, "5_color_format"},
                       {'6', 0xFFAA00, "6_color_format"},
                       {'7', 0xAAAAAA, "7_color_format"},
                       {'8', 0x555555, "8_color_format"},
                       {'9', 0x5555FF, "9_color_format"},
                       {'a', 0x55FF55, "a_color_format"},
                       {'b', 0x55FFFF, "b_color_format"},
                       {'c', 0xFF5555, "c_color_format"},
                       {'d', 0xFF55FF, "d_color_format"},
                       {'e', 0xFFFF55, "e_color_format"},
                       {'f', 0xFFFFFF, "f_color_format"},
                       {'g', 0xDDD605, nullptr},
                       {'h', 0xE3D4D1, "material_quartz_color"},
                       {'i', 0xCECACA, "material_iron_color"},
                       {'j', 0x443A3B, "material_netherite_color"},
                       {'m', 0x971607, "material_redstone_color"},
                       {'n', 0xB4684D, "material_copper_color"},
                       {'p', 0xDEB12D, "material_gold_color"},
                       {'q', 0x47A036, "material_emerald_color"},
                       {'s', 0x2CBAA8, "material_diamond_color"},
                       {'t', 0x21497B, "material_lapis_color"},
                       {'u', 0x9A5CC6, "material_amethyst_color"},
                       {'v', 0xEB7114, "material_resin_color"}};

CodeColor* find(char code) {
    code = static_cast<char>(std::tolower(static_cast<unsigned char>(code)));
    for (CodeColor& c : kColors)
        if (c.code == code) return &c;
    return nullptr;
}

} // namespace

bool formatCodeColor(char code, Vec4& out) {
    const CodeColor* c = find(code);
    if (!c) return false;
    out = {((c->rgb >> 16) & 0xFF) / 255.0f, ((c->rgb >> 8) & 0xFF) / 255.0f, (c->rgb & 0xFF) / 255.0f, 1.0f};
    return true;
}

const char* formatColorVariable(char code) {
    const CodeColor* c = find(code);
    return c ? c->variable : nullptr;
}

void setFormatCodeColor(char code, const Vec4& color) {
    auto byte = [](float v) { return static_cast<uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    if (CodeColor* c = find(code)) c->rgb = byte(color.x) << 16 | byte(color.y) << 8 | byte(color.z);
}

std::vector<TextRun> formatRuns(const std::string& s, Vec4& color, const Vec4& reset) {
    std::vector<TextRun> runs;
    std::string cur;
    for (size_t i = 0; i < s.size(); ++i) {
        if (!isCodeAt(s, i)) {
            cur += s[i];
            continue;
        }
        if (!cur.empty()) runs.push_back({std::move(cur), color});
        cur.clear();
        const char code = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i + 2])));
        Vec4 c;
        if (code == 'r') color = {reset.x, reset.y, reset.z, color.w};
        else if (formatCodeColor(code, c)) color = {c.x, c.y, c.z, color.w};
        i += 2;
    }
    if (!cur.empty()) runs.push_back({std::move(cur), color});
    return runs;
}

std::string stripFormatting(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (isCodeAt(s, i)) {
            i += 2;
            continue;
        }
        out += s[i];
    }
    return out;
}

bool hasFormatting(const std::string& s) {
    for (size_t i = 0; i + 1 < s.size(); ++i)
        if (static_cast<uint8_t>(s[i]) == 0xC2 && static_cast<uint8_t>(s[i + 1]) == 0xA7) return true;
    return false;
}

} // namespace brera
