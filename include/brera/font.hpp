// JSON-UI bitmap font. Measures and lays out a text run into textured glyph
// quads, as a bitmap font does. Renderer-agnostic: it emits Image UIDrawCmds against a font
// atlas texture, which the normal Image tessellation path turns into vertices — so text
// becomes just more textured quads, exactly as the game treats glyphs.
//
// The classic Minecraft bitmap font (font/default8.png) is a 16x16 grid of ASCII cells.
// Each char's advance comes from scanning its
// cell right-to-left for the last inked column: advance = rightmostCol * (8/cellW) + 1
// in 8px-em units (space is forced to 4). Each glyph is drawn as an
// em-square cell (full-cell UV) and advances the pen by that trimmed width — narrow
// glyphs leave transparent space to the right, so the square cells overlap harmlessly.
// This backend covers code points 0..255; a TTF-atlas backend (the real
// UI font) is a follow-up behind the same IFont interface.
#pragma once
#include "brera/base.hpp"
#include "brera/draw.hpp"
#include "porta/image.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace brera {
class PackSource;
}

namespace brera {

// A font backend: measures runs and emits glyph quads. Sizes are in "em" units (the
// nominal glyph box); the caller scales by the text component's font_scale_factor etc.
struct IFont {
    virtual ~IFont() = default;
    virtual float lineHeight() const = 0;                       // em glyph height (one line's box)
    // em advance between wrapped lines (> lineHeight for inter-line spacing).
    virtual float wrapHeight() const { return lineHeight(); }
    // Whether runs are drawn from a whole-pixel origin.
    virtual bool isScreenPixelAligned() const { return false; }
    // The divisor `override_height` is taken against:
    // override_height / (scaleFactor * the default font height). Bitmap 1, TrueType 4/3.
    virtual float scaleFactor() const { return 1.0f; }
    // The font a label's `font_type` draws with. A single font answers itself; FontLibrary routes.
    virtual const IFont& forType(const std::string& fontType) const {
        (void)fontType;
        return *this;
    }
    virtual float measure(const std::string& utf8) const = 0;   // run width, em units
    virtual const std::string& textureName() const = 0;         // atlas, pack-rel, no ext
    // Appends glyph quads (Image commands against textureName()) for `utf8` with its
    // left baseline-top at pen (x,y), each glyph scaled by `scale`, tinted `color` and
    // carrying `clip`. Returns the pen x after the run.
    virtual float buildGlyphs(const std::string& utf8, float x, float y, float scale, const Vec4& color,
                              const LayoutRect& clip, std::vector<UIDrawCmd>& out) const = 0;
};

class UnicodePages;

class BitmapFont : public IFont {
public:
    // Builds from the loaded ASCII sheet (e.g. font/default8.png) and its pack-relative
    // texture name (no extension). A 16x16 grid is assumed (the Bedrock bitmap layout).
    BitmapFont(const Image& asciiSheet, std::string textureName);

    float lineHeight() const override { return mEmHeight; }
    float wrapHeight() const override { return kWrapHeight; }
    bool isScreenPixelAligned() const override { return true; }
    float measure(const std::string& utf8) const override;
    const std::string& textureName() const override { return mTextureName; }
    float buildGlyphs(const std::string& utf8, float x, float y, float scale, const Vec4& color, const LayoutRect& clip,
                      std::vector<UIDrawCmd>& out) const override;
    // Code points past the ASCII sheet from Minecraft's Unicode pages (font/glyph_XX.png: a server
    // pack's private-use icons, U+E1xx), as the TTF fonts fall back; '?' without one.
    void setFallback(const UnicodePages* pages) { mFallback = pages; }

    // Wrapped lines sit 10em apart (the font height is 8): 2em of leading.
    static constexpr float kWrapHeight = 10.0f;

private:
    float advanceEm(uint32_t cp) const; // em-unit advance for a code point (0..255)

    std::string mTextureName;
    int mSheetW = 128, mSheetH = 128;   // atlas pixel size
    int mCols = 16, mRows = 16;         // glyph grid
    float mEmHeight = 8.0f;             // nominal glyph height (em)
    std::array<float, 256> mAdvance{};  // per-char advance, em units
    const UnicodePages* mFallback = nullptr;
};

// A TrueType font as Minecraft Earth's packs ship it: a glyph sheet pre-rendered to a texture
// (fonts/<Name>00_ttf.png, 1024², ~2× oversampled, antialiased) plus its `.glyph_info` metrics, so no
// TTF rasterizer is needed. Metrics are in render-size units (font_metadata.json
// `target_font_render_size`); the game scales them by
// DEFAULT_FONT_HEIGHT / renderSize, so a unit-scale line is 8 px tall like the bitmap font.
// The game places each glyph at pen + bearing·s with the baseline an ascent·s below the pen
// top; the hhea ascent/descent/lineGap (from the .ttf, normalized to renderSize) give the ascent
// and getWrapHeight = (ascent − descent + lineGap)·s. Not pixel-aligned; sampled bilinear.
// Minecraft's legacy Unicode bitmap pages (font/glyph_XX.png: 256 code points per page, a 16×16 grid
// of 16 px cells), the fallback for code points a font's pre-rendered sheet lacks — Latin-extended,
// Cyrillic, CJK… A locale may override pages (texts/<locale>/font/glyph_XX.png: the Japanese and
// Chinese shapes). A glyph's width is its run of opaque columns, as Minecraft measures them. Pages are
// decoded lazily on first use.
class UnicodePages {
public:
    using Loader = std::function<Image(const std::string&)>;
    explicit UnicodePages(Loader load) : mLoad(std::move(load)) {}

    void setLocale(const std::string& locale); // per-locale page overrides first (drops cached pages)

    struct Glyph {
        std::string texture; // the page, pack-relative, no extension
        int cellX = 0, cellY = 0; // cell origin, px
        int left = 0, right = 0;  // opaque column span within the cell, px (right exclusive)
    };
    // The page glyph for `cp`, or null when no page has it (or it is blank).
    const Glyph* glyph(uint32_t cp) const;

private:
    struct Page {
        std::string texture;
        std::array<Glyph, 256> glyphs{};
        std::array<bool, 256> present{};
    };
    Loader mLoad;
    std::string mLocale;
    mutable std::map<uint32_t, std::optional<Page>> mPages;
};

class TtfAtlasFont : public IFont {
public:
    // Parses `glyphInfo` (the .glyph_info bytes) and the hhea metrics from `ttf` (the .ttf bytes).
    // Returns null if either is malformed. `textureName` is the atlas, pack-relative, no extension.
    static std::unique_ptr<TtfAtlasFont> create(const std::string& glyphInfo, const std::string& ttf, float renderSize,
                                                std::string textureName);

    float lineHeight() const override { return 8.0f * scaleFactor(); } // (ascent − descent)·s
    float wrapHeight() const override { return mWrapHeight; }
    float scaleFactor() const override { return 4.0f / 3.0f; }
    float measure(const std::string& utf8) const override;
    const std::string& textureName() const override { return mTextureName; }
    float buildGlyphs(const std::string& utf8, float x, float y, float scale, const Vec4& color, const LayoutRect& clip,
                      std::vector<UIDrawCmd>& out) const override;

    struct Glyph {
        uint16_t x0 = 0, y0 = 0, x1 = 0, y1 = 0; // atlas rect, px
        float bx0 = 0, by0 = 0, advance = 0, bx1 = 0, by1 = 0; // box vs pen/baseline, render units
    };
    const Glyph& glyph(uint32_t cp) const;

    // Code points past the sheet (≥ 256) draw from these pages instead of '?'. Not owned; may be null.
    void setFallback(const UnicodePages* pages) { mFallback = pages; }

private:
    // A fallback page glyph's advance and quad scale at text scale 1 (px per page pixel).
    float pagePixel() const { return 8.0f * scaleFactor() / 16.0f; }
    const UnicodePages* mFallback = nullptr;
    std::string mTextureName;
    float mEmScale = 1.0f;            // DEFAULT_FONT_HEIGHT / renderSize
    float mAscent = 0.0f;       // render units
    float mWrapHeight = 8.0f;   // px at unit scale
    std::array<Glyph, 256> mGlyphs{};
};

// Routes a label's `font_type` to a font, following the packs' font_metadata.json aliases: when fonts in
// an alias share a glyph sheet the LAST one wins, so an alias that lists a bitmap font first and a TrueType font
// last — the usual font of every label without a font_type — draws with the TrueType one. Unknown types fall back to
// the UI font. As an IFont itself it answers for the UI font.
class FontLibrary : public IFont {
public:
    void add(const std::string& fontType, std::unique_ptr<IFont> font);
    void setUiFont(const std::string& fontType); // which registered font "default"/"" resolves to

    const IFont& forType(const std::string& fontType) const override;
    float lineHeight() const override { return ui().lineHeight(); }
    float wrapHeight() const override { return ui().wrapHeight(); }
    bool isScreenPixelAligned() const override { return ui().isScreenPixelAligned(); }
    float scaleFactor() const override { return ui().scaleFactor(); }
    float measure(const std::string& utf8) const override { return ui().measure(utf8); }
    const std::string& textureName() const override { return ui().textureName(); }
    float buildGlyphs(const std::string& utf8, float x, float y, float scale, const Vec4& color, const LayoutRect& clip,
                      std::vector<UIDrawCmd>& out) const override {
        return ui().buildGlyphs(utf8, x, y, scale, color, clip, out);
    }
    bool empty() const { return mFonts.empty(); }

private:
    const IFont& ui() const;
    std::vector<std::pair<std::string, std::unique_ptr<IFont>>> mFonts;
    std::string mUiType;
};

// Registers the pre-rendered TrueType fonts `names` (fonts/<Name>.ttf + <Name>00_ttf.glyph_info, the
// sheet fonts/<Name>00_ttf.png) under their names, each from the first pack that has it, sized by a
// fonts/font_metadata.json font_file entry's target_font_render_size. A font missing either file or
// its size is skipped. Code points past sheet 00 draw from `fallback` (may be null). Returns how many
// it added.
int addPackTtfFonts(FontLibrary& lib, const std::vector<const PackSource*>& packs,
                    const std::vector<std::string>& names, const UnicodePages* fallback);

// A label's text scale: override_height / (font.scaleFactor() ·
// DEFAULT_FONT_HEIGHT) when override_height is set, else the font_size multiplier (small 0.5,
// normal 1, large 2, extra_large 4) × font_scale_factor.
float textScale(const IFont& font, const std::string& fontSize, float fontScaleFactor, int overrideHeight);

// Wrap width meaning "no wrapping".
inline constexpr float kNoWrapWidth = 32767.0f;

// Splits `utf8` into the lines the game draws, as its text measuring does: greedy word wrap, a run
// fitting while its width at `scale`, in
// whole pixels, is at most `wrapWidthPx`. Tokens are words, single spaces, and words ending in
// '\n'; a token that fits extends the line (a trailing '\n' ends it); one that doesn't starts a
// new line (an overflowing single space stays on the old line and is dropped from the new); a token
// wider than a whole line is chopped by characters with a '-' appended unless
// `hideHyphen` (or the cut lands on a space). '\n' is stripped from the returned lines; trailing
// spaces are kept (they count toward alignment, as on device). Text with no wrap width still splits
// on '\n'. If the width can't fit even one space, the text is returned unwrapped.
std::vector<std::string> wrapText(const IFont& font, const std::string& utf8, float wrapWidthPx, float scale,
                                  bool hideHyphen = false);

// Decodes the UTF-8 code point at s[i], advancing i past it. Returns 0xFFFD on a
// malformed sequence.
uint32_t utf8Next(const std::string& s, size_t& i);

} // namespace brera
