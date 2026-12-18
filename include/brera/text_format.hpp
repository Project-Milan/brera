// Bedrock's § formatting codes in text: "§a" switches to a colour (0-9 a-f the classic sixteen, g-v
// the material colours), "§r" resets, the style codes (§l bold, §o italic, §k obfuscated, ...) are
// dropped. Fonts draw runs, so text is split into coloured runs before it reaches them.
#pragma once
#include "brera/base.hpp"

#include <string>
#include <vector>

namespace brera {

struct TextRun {
    std::string text;
    Vec4 color;
};

// The colour a § code selects (alpha 1); false for a non-colour code.
bool formatCodeColor(char code, Vec4& out);
// The UI global variable that sets a code's colour: "$7_color_format" for the classic sixteen,
// "$material_iron_color" for the material ones (packs restyle § colours through these); null for a
// code without one.
const char* formatColorVariable(char code);
// Replaces the colour a code selects, for every text drawn after (rgb; alpha ignored).
void setFormatCodeColor(char code, const Vec4& color);
// Split `s` at its codes. `color` is the colour in effect at the start (its alpha is kept for every
// run) and, on return, the one in effect at the end — so a colour carries into the next line.
// `reset` is what §r returns to.
std::vector<TextRun> formatRuns(const std::string& s, Vec4& color, const Vec4& reset);
// `s` without its codes (for measuring).
std::string stripFormatting(const std::string& s);
bool hasFormatting(const std::string& s);

} // namespace brera
