#include "brera/font.hpp"

#include "brera/log.hpp"
#include "brera/pack_source.hpp"
#include "brera/text_format.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace brera {

namespace {

// A Unicode-page glyph in font units (`unit`: one unit of the 8-unit font height, scaled). As
// the game scales a page's pixels: 8 / cell size for a language page
// (its 16 px cell drawn a line tall), 1 for the private-use pages (0xE000-0xF8FF, a pack's icons:
// the cell drawn at its own pixel size, so a 16 px icon is two lines tall) — whose quad the game
// centres on the line and draws in white (only the text's alpha). The advance is the opaque
// width plus one unit.
bool privateUse(uint32_t cp) { return cp >= 0xE000 && cp <= 0xF8FF; }
float pagePixelOf(uint32_t cp, float unit) { return privateUse(cp) ? unit : unit * 8.0f / 16.0f; }
float pageAdvance(const UnicodePages::Glyph& pg, uint32_t cp, float unit) {
    return static_cast<float>(pg.right - pg.left) * pagePixelOf(cp, unit) + unit;
}
float pageGlyph(const UnicodePages::Glyph& pg, uint32_t cp, float unit, float x, float y, const Vec4& color,
                const LayoutRect& clip, std::vector<UIDrawCmd>& out) {
    const float px = pagePixelOf(cp, unit);
    UIDrawCmd q;
    q.kind = UICmdKind::Image;
    q.texture = pg.texture;
    q.color = privateUse(cp) ? Vec4{1, 1, 1, color.w} : color;
    q.clip = clip;
    const float height = 16.0f * px; // the cell; a language page's is the 8-unit line
    q.rect = {x, y + (8.0f * unit - height) * 0.5f, static_cast<float>(pg.right - pg.left) * px, height, true};
    q.uv = {static_cast<float>(pg.cellX + pg.left), static_cast<float>(pg.cellY)};
    q.uvSize = {static_cast<float>(pg.right - pg.left), 16.0f};
    out.push_back(std::move(q));
    return x + pageAdvance(pg, cp, unit);
}

} // namespace

uint32_t utf8Next(const std::string& s, size_t& i) {
    if (i >= s.size()) return 0;
    uint8_t c = static_cast<uint8_t>(s[i]);
    auto cont = [&](size_t k) { return i + k < s.size() && (static_cast<uint8_t>(s[i + k]) & 0xC0) == 0x80; };
    if (c < 0x80) {
        ++i;
        return c;
    }
    if ((c & 0xE0) == 0xC0 && cont(1)) {
        uint32_t cp = ((c & 0x1F) << 6) | (static_cast<uint8_t>(s[i + 1]) & 0x3F);
        i += 2;
        return cp;
    }
    if ((c & 0xF0) == 0xE0 && cont(1) && cont(2)) {
        uint32_t cp = ((c & 0x0F) << 12) | ((static_cast<uint8_t>(s[i + 1]) & 0x3F) << 6) |
                      (static_cast<uint8_t>(s[i + 2]) & 0x3F);
        i += 3;
        return cp;
    }
    if ((c & 0xF8) == 0xF0 && cont(1) && cont(2) && cont(3)) {
        uint32_t cp = ((c & 0x07) << 18) | ((static_cast<uint8_t>(s[i + 1]) & 0x3F) << 12) |
                      ((static_cast<uint8_t>(s[i + 2]) & 0x3F) << 6) | (static_cast<uint8_t>(s[i + 3]) & 0x3F);
        i += 4;
        return cp;
    }
    ++i; // malformed
    return 0xFFFD;
}

BitmapFont::BitmapFont(const Image& sheet, std::string textureName) : mTextureName(std::move(textureName)) {
    if (sheet.valid()) {
        mSheetW = sheet.width;
        mSheetH = sheet.height;
    }
    const int cellW = mSheetW / mCols;
    const int cellH = mSheetH / mRows;
    mEmHeight = 8.0f; // the bitmap font's nominal em (BitmapFont renders 8px glyphs)

    // Per-char advance: scan each cell right-to-left for the last inked (alpha>0) column.
    // advance = rightmostCol * (8/cellW) + 1 in em units; space (0x20) is forced to 4.
    // Without a valid sheet, fall back to 8/4.
    const float emPerCol = cellW > 0 ? 8.0f / static_cast<float>(cellW) : 1.0f;
    for (int code = 0; code < 256; ++code) {
        if (code == ' ') {
            mAdvance[code] = 4.0f;
            continue;
        }
        if (code == '\n') { // a line break, never drawn (wrapText splits on it)
            mAdvance[code] = 0.0f;
            continue;
        }
        if (!sheet.valid() || cellW <= 0 || cellH <= 0) {
            mAdvance[code] = (code == 0 || code == '\n' || code == '\t') ? 0.0f : 8.0f;
            continue;
        }
        const int cx = (code % mCols) * cellW;
        const int cy = (code / mCols) * cellH;
        int rightmost = 0; // count of columns up to and including the last inked one
        for (int col = cellW - 1; col >= 0; --col) {
            bool inked = false;
            for (int row = 0; row < cellH; ++row) {
                size_t px = (static_cast<size_t>(cy + row) * mSheetW + (cx + col)) * 4 + 3; // alpha byte
                if (px < sheet.rgba.size() && sheet.rgba[px] != 0) {
                    inked = true;
                    break;
                }
            }
            if (inked) {
                rightmost = col + 1;
                break;
            }
        }
        mAdvance[code] = static_cast<float>(rightmost) * emPerCol + 1.0f;
    }
}

float BitmapFont::advanceEm(uint32_t cp) const {
    if (cp < 256) return mAdvance[cp];
    return mAdvance['?']; // outside the ASCII sheet (TTF-atlas backend is a follow-up)
}

float BitmapFont::measure(const std::string& utf8) const {
    float w = 0;
    size_t i = 0;
    while (i < utf8.size()) {
        const uint32_t cp = utf8Next(utf8, i);
        if (cp >= 256 && mFallback)
            if (const UnicodePages::Glyph* pg = mFallback->glyph(cp)) { // a 16px page cell is the em square
                w += pageAdvance(*pg, cp, mEmHeight / 8.0f);
                continue;
            }
        w += advanceEm(cp);
    }
    return w;
}

float BitmapFont::buildGlyphs(const std::string& utf8, float x, float y, float scale, const Vec4& color,
                              const LayoutRect& clip, std::vector<UIDrawCmd>& out) const {
    const float cellW = static_cast<float>(mSheetW) / static_cast<float>(mCols);
    const float cellH = static_cast<float>(mSheetH) / static_cast<float>(mRows);
    const float glyphPx = mEmHeight * scale; // the em-square the engine draws per glyph

    size_t i = 0;
    while (i < utf8.size()) {
        uint32_t cp = utf8Next(utf8, i);
        if (cp == '\n') { // caller handles multi-line placement; be forgiving
            continue;
        }
        if (cp >= 256 && mFallback)
            if (const UnicodePages::Glyph* pg = mFallback->glyph(cp)) {
                x = pageGlyph(*pg, cp, mEmHeight / 8.0f * scale, x, y, color, clip, out);
                continue;
            }
        uint32_t draw = cp < 256 ? cp : static_cast<uint32_t>('?');
        if (draw != ' ') { // space advances but draws nothing
            const int gx = static_cast<int>(draw) % mCols;
            const int gy = static_cast<int>(draw) / mCols;
            UIDrawCmd g;
            g.kind = UICmdKind::Image;
            g.texture = mTextureName;
            g.color = color;
            g.clip = clip;
            g.rect = {x, y, glyphPx, glyphPx, true};
            g.uv = {static_cast<float>(gx) * cellW, static_cast<float>(gy) * cellH};
            g.uvSize = {cellW, cellH};
            out.push_back(std::move(g));
        }
        x += advanceEm(cp) * scale;
    }
    return x;
}

namespace {

uint16_t be16(const std::string& b, size_t o) {
    return o + 2 <= b.size() ? static_cast<uint16_t>((static_cast<uint8_t>(b[o]) << 8) | static_cast<uint8_t>(b[o + 1]))
                             : 0;
}
uint32_t be32(const std::string& b, size_t o) { return (static_cast<uint32_t>(be16(b, o)) << 16) | be16(b, o + 2); }
template <typename T>
T le(const std::string& b, size_t o) {
    T v{};
    if (o + sizeof(T) <= b.size()) std::memcpy(&v, b.data() + o, sizeof(T));
    return v;
}

} // namespace

std::unique_ptr<TtfAtlasFont> TtfAtlasFont::create(const std::string& gi, const std::string& ttf, float renderSize,
                                                   std::string textureName) {
    // .glyph_info: u32 version(2), u32 sheet count(1), u32 glyph count(256), u32[256] code point →
    // record index, 256 × 28-byte records {u16 x0,y0,x1,y1; f32 bx0,by0,advance,bx1,by1},
    // then a trailer
    // (u32 sheet size 1024, u8). UVs are atlas pixels; the renderer normalizes by the texture size.
    constexpr size_t kTable = 12, kCount = 256, kRecords = kTable + 4 * kCount, kRec = 28;
    if (renderSize <= 0.0f || le<uint32_t>(gi, 8) != kCount || gi.size() < kRecords + kRec * kCount) return nullptr;

    // hhea ascent/descent/lineGap (big-endian i16 at +4/+6/+8), normalized so ascent−descent =
    // renderSize.
    const uint16_t numTables = be16(ttf, 4);
    size_t hhea = 0;
    for (uint16_t t = 0; t < numTables; ++t) {
        const size_t rec = 12 + 16 * static_cast<size_t>(t);
        if (ttf.compare(rec, 4, "hhea") == 0) hhea = be32(ttf, rec + 8);
    }
    if (!hhea || hhea + 10 > ttf.size()) return nullptr;
    const float ascent = static_cast<int16_t>(be16(ttf, hhea + 4)), descent = static_cast<int16_t>(be16(ttf, hhea + 6));
    const float gap = static_cast<int16_t>(be16(ttf, hhea + 8));
    if (ascent - descent <= 0.0f) return nullptr;
    const float norm = renderSize / (ascent - descent);

    auto f = std::unique_ptr<TtfAtlasFont>(new TtfAtlasFont());
    f->mTextureName = std::move(textureName);
    // The default font height / renderSize, drawn × the scale factor (4/3):
    // the factor that makes a unit-scale TTF line match the bitmap font's visual size (cap 7px), and
    // which override_height divides back out so override_height is the
    // drawn em height. Pinned against device captures: override_height 24 → ~15.6px stack digits.
    f->mEmScale = 8.0f / renderSize * f->scaleFactor();
    f->mAscent = ascent * norm;
    f->mWrapHeight = (ascent - descent + gap) * norm * f->mEmScale;
    for (size_t cp = 0; cp < kCount; ++cp) {
        const size_t idx = le<uint32_t>(gi, kTable + 4 * cp);
        const size_t o = kRecords + kRec * std::min(idx, kCount - 1);
        Glyph& g = f->mGlyphs[cp];
        g.x0 = le<uint16_t>(gi, o);
        g.y0 = le<uint16_t>(gi, o + 2);
        g.x1 = le<uint16_t>(gi, o + 4);
        g.y1 = le<uint16_t>(gi, o + 6);
        g.bx0 = le<float>(gi, o + 8);
        g.by0 = le<float>(gi, o + 12);
        g.advance = le<float>(gi, o + 16);
        g.bx1 = le<float>(gi, o + 20);
        g.by1 = le<float>(gi, o + 24);
    }
    return f;
}

const TtfAtlasFont::Glyph& TtfAtlasFont::glyph(uint32_t cp) const {
    return mGlyphs[cp < 256 ? cp : static_cast<uint32_t>('?')]; // sheet 00 only; other sheets are a follow-up
}

void UnicodePages::setLocale(const std::string& locale) {
    if (locale == mLocale) return;
    mLocale = locale;
    mPages.clear();
}

const UnicodePages::Glyph* UnicodePages::glyph(uint32_t cp) const {
    const uint32_t page = cp >> 8;
    auto it = mPages.find(page);
    if (it == mPages.end()) {
        char hex[8];
        std::snprintf(hex, sizeof hex, "%02X", page & 0xFFu);
        std::optional<Page> loaded;
        if (page <= 0xFF)
            for (const std::string& dir :
                 {mLocale.empty() ? std::string() : "texts/" + mLocale + "/font/", std::string("font/")}) {
                if (dir.empty()) continue;
                const std::string tex = dir + "glyph_" + hex;
                Image im = mLoad ? mLoad(tex) : Image{};
                if (!im.valid() || im.width < 16 || im.height < 16) continue;
                Page p;
                p.texture = tex;
                const int cw = im.width / 16, ch = im.height / 16;
                for (int g = 0; g < 256; ++g) {
                    const int cx = (g % 16) * cw, cy = (g / 16) * ch;
                    int left = cw, right = 0;
                    for (int x = 0; x < cw; ++x)
                        for (int y = 0; y < ch; ++y)
                            if (im.rgba[(static_cast<size_t>(cy + y) * im.width + cx + x) * 4 + 3] > 0) {
                                left = std::min(left, x);
                                right = std::max(right, x + 1);
                                break;
                            }
                    if (right > left) {
                        p.glyphs[g] = {tex, cx, cy, left, right};
                        p.present[g] = true;
                    }
                }
                loaded = std::move(p);
                break;
            }
        it = mPages.emplace(page, std::move(loaded)).first;
    }
    if (!it->second || !it->second->present[cp & 0xFF]) return nullptr;
    return &it->second->glyphs[cp & 0xFF];
}

float TtfAtlasFont::measure(const std::string& utf8) const {
    float w = 0.0f;
    size_t i = 0;
    while (i < utf8.size()) {
        uint32_t cp = utf8Next(utf8, i);
        if (cp == '\n') continue;
        if (cp >= 256 && mFallback)
            if (const UnicodePages::Glyph* pg = mFallback->glyph(cp)) {
                w += pageAdvance(*pg, cp, pagePixel() * 2.0f);
                continue;
            }
        w += glyph(cp).advance * mEmScale;
    }
    return w;
}

float TtfAtlasFont::buildGlyphs(const std::string& utf8, float x, float y, float scale, const Vec4& color,
                                const LayoutRect& clip, std::vector<UIDrawCmd>& out) const {
    const float k = mEmScale * scale;
    size_t i = 0;
    while (i < utf8.size()) {
        uint32_t cp = utf8Next(utf8, i);
        if (cp == '\n') continue;
        if (cp >= 256 && mFallback)
            if (const UnicodePages::Glyph* pg = mFallback->glyph(cp)) {
                x = pageGlyph(*pg, cp, pagePixel() * 2.0f * scale, x, y, color, clip, out);
                continue;
            }
        const Glyph& g = glyph(cp);
        if (g.x1 > g.x0 && g.y1 > g.y0 && cp != ' ') {
            UIDrawCmd q;
            q.kind = UICmdKind::Image;
            q.texture = mTextureName;
            q.color = color;
            q.clip = clip;
            q.bilinear = true; // antialiased, oversampled atlas
            q.textSmooth = true; // the smooth text material
            q.rect = {x + g.bx0 * k, y + (g.by0 + mAscent) * k, (g.bx1 - g.bx0) * k, (g.by1 - g.by0) * k, true};
            q.uv = {static_cast<float>(g.x0), static_cast<float>(g.y0)};
            q.uvSize = {static_cast<float>(g.x1 - g.x0), static_cast<float>(g.y1 - g.y0)};
            out.push_back(std::move(q));
        }
        x += g.advance * k;
    }
    return x;
}

void FontLibrary::add(const std::string& fontType, std::unique_ptr<IFont> font) {
    if (font) mFonts.emplace_back(fontType, std::move(font));
}

void FontLibrary::setUiFont(const std::string& fontType) { mUiType = fontType; }

const IFont& FontLibrary::ui() const {
    for (const auto& [type, f] : mFonts)
        if (type == mUiType) return *f;
    return *mFonts.front().second;
}

const IFont& FontLibrary::forType(const std::string& fontType) const {
    for (const auto& [type, f] : mFonts)
        if (type == fontType) return *f;
    return ui();
}

int addPackTtfFonts(FontLibrary& lib, const std::vector<const PackSource*>& packs,
                    const std::vector<std::string>& names, const UnicodePages* fallback) {
    std::map<std::string, float> renderSize; // font_file -> target_font_render_size
    for (const PackSource* p : packs) {
        if (!p->exists("fonts/font_metadata.json")) continue;
        try {
            const nlohmann::json meta = p->readJson("fonts/font_metadata.json");
            for (const auto& f : meta.value("fonts", nlohmann::json::array()))
                if (f.contains("target_font_render_size") && f.contains("font_file"))
                    renderSize.emplace(f["font_file"].get<std::string>(), f["target_font_render_size"].get<float>());
        } catch (const std::exception& e) {
            PORTA_WARN(kLog, "{}/fonts/font_metadata.json: malformed, its fonts keep the default size: {}", p->label(),
                       e.what());
        }
    }
    int added = 0;
    for (const std::string& name : names) {
        const std::string base = "fonts/" + name;
        auto size = renderSize.find(base);
        if (size == renderSize.end()) continue;
        for (const PackSource* p : packs) {
            if (!p->exists(base + ".ttf") || !p->exists(base + "00_ttf.glyph_info")) continue;
            auto ttf = TtfAtlasFont::create(p->readText(base + "00_ttf.glyph_info"), p->readText(base + ".ttf"),
                                            size->second, base + "00_ttf");
            if (!ttf) break;
            ttf->setFallback(fallback);
            lib.add(name, std::move(ttf));
            ++added;
            break;
        }
    }
    return added;
}

float textScale(const IFont& font, const std::string& fontSize, float fontScaleFactor, int overrideHeight) {
    if (overrideHeight != 0) return static_cast<float>(overrideHeight) / (font.scaleFactor() * 8.0f);
    float mul = 1.0f; // "normal" / unspecified
    if (fontSize == "small") mul = 0.5f;
    else if (fontSize == "large") mul = 2.0f;
    else if (fontSize == "extra_large") mul = 4.0f;
    return mul * fontScaleFactor;
}

std::vector<std::string> wrapText(const IFont& font, const std::string& s, float wrapWidthPx, float scale,
                                  bool hideHyphen) {
    std::vector<std::string> lines;
    if (s.empty()) return lines;
    if (scale <= 0.0f) scale = 1.0f;
    auto emit = [&](std::string l) {
        if (!l.empty() && l.back() == '\n') l.pop_back();
        lines.push_back(std::move(l));
    };
    // Width as drawn: § formatting codes take no room (a "§r08:52" clock fits its 33px label).
    const bool formatted = hasFormatting(s);
    auto measure = [&](const std::string& t) { return font.measure(formatted ? stripFormatting(t) : t); };
    // The label layout the UI draws: a run fits
    // while its width (whole pixels at the label's scale) is at most the wrap
    // width — a label exactly as wide as its text (a 100%-sized text shadow) keeps it on one line.
    const float maxPx = std::floor(wrapWidthPx);
    auto fits = [&](const std::string& t) { return std::floor(measure(t) * scale) <= maxPx; };
    if (!fits(" ")) { // too narrow to wrap at all: only explicit newlines break
        size_t a = 0;
        for (size_t b; (b = s.find('\n', a)) != std::string::npos; a = b + 1) lines.push_back(s.substr(a, b - a));
        lines.push_back(s.substr(a));
        return lines;
    }

    // Cut `run` (wider than a line) into full lines, each the longest code-point
    // prefix that still fits with its hyphen; returns the remainder that fits on a line.
    auto chop = [&](std::string run) {
        while (!fits(run)) {
            size_t cut = 0, i = 0;
            while (i < run.size()) {
                size_t j = i;
                const uint32_t cp = utf8Next(run, j);
                if (cp == 0xA7 && j < run.size()) utf8Next(run, j); // a § code stays whole
                // The hyphen's width counts only when one is drawn.
                if (cut > 0 && !fits(run.substr(0, j) + (hideHyphen ? "" : "-"))) break;
                cut = i = j; // always take at least one code point so the loop advances
            }
            if (cut >= run.size()) break;
            std::string head = run.substr(0, cut);
            if (!hideHyphen && head.back() != ' ') head += '-';
            emit(std::move(head));
            run.erase(0, cut);
        }
        return run;
    };

    std::string line;
    size_t i = 0;
    while (i < s.size()) {
        // Next token: a single space, or a word running to (not including) the next space, or to
        // (including) a newline that comes first.
        size_t end = i + 1;
        if (s[i] != ' ') {
            size_t sp = s.find(' ', i), nl = s.find('\n', i);
            end = sp == std::string::npos ? s.size() : sp;
            if (nl != std::string::npos && nl < end) end = nl + 1;
        }
        std::string tok = s.substr(i, end - i);
        i = end;

        std::string cand = line + tok;
        if (fits(cand)) {
            line = std::move(cand);
        } else if (!fits(tok)) {
            line = chop(std::move(cand)); // a word longer than a whole line
        } else {
            if (tok == " ") { // an overflowing space ends the old line, not the new one
                line += tok;
                tok.clear();
                if (i < s.size() && s[i] == '\n') ++i;
            }
            emit(std::move(line));
            line = std::move(tok);
        }
        if (!line.empty() && line.back() == '\n') {
            emit(std::move(line));
            line.clear();
        }
    }
    if (!line.empty()) emit(std::move(line));
    return lines;
}

} // namespace brera
