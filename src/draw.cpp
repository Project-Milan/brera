#include "brera/draw.hpp"
#include "brera/expression.hpp"

#include "brera/text_format.hpp"

#include "brera/font.hpp"
#include "brera/localizer.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace brera {
namespace {

// Expand a Text command into glyph quads (Image commands) via the font: word-wrap it into lines
// (wrapText), stacked a wrap-height apart, each aligned (left/right/center
// across the rect width) on its own, with an optional 1px shadow.
std::vector<UIDrawCmd> expandText(const UIDrawCmd& c, const IFont* lib) {
    std::vector<UIDrawCmd> out;
    if (!lib || c.text.empty()) return out;
    const IFont* font = &lib->forType(c.fontType);
    float scale = textScale(*font, c.fontSize, c.fontScale, c.overrideHeight) * c.scaleMul;
    if (scale <= 0) scale = 1.0f;
    float y = c.rect.y;
    Vec4 carry = c.color;             // a § colour carries into the following wrapped lines
    long long budget = c.revealBytes; // an animated text: laid out whole, drawn up to here
    size_t source = 0;                // where the line starts in c.text (the bytes the budget counts)
    for (const std::string& whole : wrapText(*font, c.text, c.wrapWidth, scale, c.hideHyphen)) {
        if (c.revealBytes >= 0 && budget <= 0) break;
        std::string line = whole;
        if (c.revealBytes >= 0) {
            size_t n = std::min<size_t>(line.size(), static_cast<size_t>(budget));
            while (n > 0 && n < line.size() && (static_cast<unsigned char>(line[n]) & 0xC0) == 0x80)
                --n; // whole characters
            // Never between a § and its code letter (the code shows nothing: take it with the §).
            if (n >= 2 && n < line.size() && static_cast<unsigned char>(line[n - 2]) == 0xC2 &&
                static_cast<unsigned char>(line[n - 1]) == 0xA7)
                ++n;
            // The source bytes this line took: its text (a space it broke at stays in it), less a hyphen
            // the chop added, plus a '\n' it ended on (stripped from the line).
            size_t consumed = line.size();
            if (consumed > 0 && line.back() == '-' && c.text.compare(source, consumed, line) != 0) --consumed;
            if (source + consumed < c.text.size() && c.text[source + consumed] == '\n') ++consumed;
            source += consumed;
            budget -= static_cast<long long>(consumed);
            line.resize(n);
        }
        // A line without codes of its own still takes a colour carried from the line before.
        const bool carried = carry.x != c.color.x || carry.y != c.color.y || carry.z != c.color.z;
        const bool formatted = carried || hasFormatting(line);
        // Aligned by the whole line (as it will be once shown), its § codes taking no width.
        float w = font->measure(hasFormatting(whole) ? stripFormatting(whole) : whole) * scale;
        float x = c.rect.x;
        if (c.alignment == 1) x = c.rect.x + c.rect.w - w;               // right
        else if (c.alignment == 2) x = c.rect.x + (c.rect.w - w) * 0.5f; // center
        // The game floors the run origin to the screen pixel for a pixel-aligned font (the
        // bitmap font is); a centred odd-width line would otherwise land its glyphs on half pixels.
        if (font->isScreenPixelAligned()) {
            x = std::floor(x);
            y = std::floor(y);
        }
        if (c.shadow) { // the shadow: the run again at +shadow_offset in shadow_color
            Vec4 sh = c.shadowColor;
            sh.w *= c.color.w;
            // The offset is added before the text transform, so it grows with the drawn glyph scale
            // (font scale × the font's scale factor): ~2px under a 24px stack count, as on device.
            const float k = scale * font->scaleFactor();
            float sx = x + c.shadowOffset.x * k, sy = y + c.shadowOffset.y * k;
            if (font->isScreenPixelAligned()) {
                sx = std::floor(sx);
                sy = std::floor(sy);
            }
            if (!formatted) {
                font->buildGlyphs(line, sx, sy, scale, sh, c.clip, out);
            } else {
                // A coloured run's shadow is that colour at a quarter brightness.
                Vec4 col = carry;
                for (const TextRun& run : formatRuns(line, col, c.color)) {
                    const bool own = run.color.x == c.color.x && run.color.y == c.color.y && run.color.z == c.color.z;
                    const Vec4 rs =
                        own ? sh : Vec4{run.color.x * 0.25f, run.color.y * 0.25f, run.color.z * 0.25f, sh.w};
                    sx = font->buildGlyphs(run.text, sx, sy, scale, rs, c.clip, out);
                }
            }
        }
        if (!formatted) {
            font->buildGlyphs(line, x, y, scale, c.color, c.clip, out);
        } else {
            for (const TextRun& run : formatRuns(line, carry, c.color))
                x = font->buildGlyphs(run.text, x, y, scale, run.color, c.clip, out);
        }
        y += font->wrapHeight() * scale;
    }
    return out;
}

// Pixel-snap a rect the way the game does: top-left floored, bottom-
// right ceiled. GUI
// scale is 1 here — the physical-pixel grid is applied by the ortho projection.
LayoutRect snapRect(const LayoutRect& r) {
    float x0 = std::floor(r.x);
    float y0 = std::floor(r.y);
    float x1 = std::ceil(r.x + r.w);
    float y1 = std::ceil(r.y + r.h);
    return {x0, y0, x1 - x0, y1 - y0, true};
}

// Intersect two clip rects. An unsolved `a` means "no clip yet" => take `b`.
LayoutRect clipIntersect(const LayoutRect& a, const LayoutRect& b) {
    if (!a.solved) return b;
    float x0 = std::max(a.x, b.x), y0 = std::max(a.y, b.y);
    float x1 = std::min(a.x + a.w, b.x + b.w), y1 = std::min(a.y + a.h, b.y + b.h);
    if (x1 < x0) x1 = x0;
    if (y1 < y0) y1 = y0;
    return {x0, y0, x1 - x0, y1 - y0, true};
}

int alignFromString(const std::string& s) {
    if (s == "right") return 1;
    if (s == "center" || s == "centered") return 2;
    return 0; // left / unspecified
}

// The `custom` renderers that draw an item's inventory icon (all equivalent for our purposes).
bool isItemRenderer(const std::string& renderer) { return renderer.ends_with("item_renderer"); }

// Resolve a label's displayed text, mirroring the engine's two-step (bind → I18n):
//   1. A "#ref" text is a view binding: the matching binding wrote its value into this control's bag
//      (targetProperty defaults to the source name, see ui_binding), so read it here. An UNBOUND ref
//      renders empty — the engine shows nothing for a binding with no value, never the raw "#key".
//      Numbers/bools are stringified; a whole number drops its decimals.
//   2. The resulting string (a literal, a loc key, or a bound string) is run through the .lang table
//      when `loc` is set and the label localizes: a known key is translated, an unknown one passes
//      through unchanged. Numeric/bool values skip localization (already final).
std::string resolveText(const UIControl& c, const std::string& text, const Localizer* loc) {
    std::string s;
    if (!text.empty() && text[0] == '#') {
        const PropertyBag::Value* v = c.bag.get(text);
        if (!v) return {}; // unbound binding → draw nothing
        if (v->is_boolean()) return v->get<bool>() ? "true" : "false";
        if (v->is_number()) return numberText(v->get<double>()); // whole number -> no decimals
        if (!v->is_string()) return {};
        s = v->get<std::string>();
    } else {
        s = text;
    }
    const bool localize = c.text ? c.text->localize : true;
    return (loc && localize) ? loc->get(s) : s;
}

// A bag value as a float (0 when absent / non-numeric).
float bagFloat(const UIControl& c, const char* key) {
    const PropertyBag::Value* v = c.bag.get(key);
    return v && v->is_number() ? v->get<float>() : 0.0f;
}

// The `progress_bar_renderer` custom control: hidden unless
// #progress_bar_visible; ratio = #progress_bar_current_amount / #progress_bar_total_amount. In
// durability mode (property_bag.is_durability — item durability bars) the bar box grows 1px each way,
// is filled BLACK, and the fill runs to x + (w+1)·ratio (floored; `round_value` truncates instead),
// at least 1px and snapped to the end when < 1px remains, coloured (1−ratio, ratio, 0): green when
// whole, red when nearly broken. The non-durability colours (renderer defaults) aren't pinned yet,
// so only durability bars draw.
void emitProgressBar(const UIControl& c, float alpha, const LayoutRect& clip, UIDrawList& out) {
    const nlohmann::json bagDefaults = c.props.value("property_bag", nlohmann::json::object());
    if (!bagDefaults.value("is_durability", false)) return;
    const PropertyBag::Value* vis = c.bag.get("#progress_bar_visible");
    if (!vis || !vis->is_boolean() || !vis->get<bool>()) return;
    const float total = bagFloat(c, "#progress_bar_total_amount");
    if (total <= 0.0f) return;
    const float ratio = std::clamp(bagFloat(c, "#progress_bar_current_amount") / total, 0.0f, 1.0f);
    const float w = c.rect.w + 1.0f, h = c.rect.h + 1.0f;
    const float x0 = std::floor(c.rect.x), y0 = std::floor(c.rect.y);
    const float x1 = std::floor(c.rect.x + w), y1 = std::floor(c.rect.y + h);
    float fill = bagDefaults.value("round_value", false) ? c.rect.x + static_cast<float>(static_cast<int>(w * ratio))
                                                         : std::floor(c.rect.x + w * ratio);
    if (x1 - fill < 1.0f) fill = x1;
    fill = std::max(fill, x0 + 1.0f);
    auto quad = [&](float xe, const Vec4& col) {
        UIDrawCmd cmd;
        cmd.kind = UICmdKind::FillRect;
        cmd.rect = {x0, y0, xe - x0, y1 - y0, true};
        cmd.clip = clip;
        cmd.color = col;
        out.cmds.push_back(std::move(cmd));
    };
    quad(x1, {0.0f, 0.0f, 0.0f, alpha});
    quad(fill, {1.0f - ratio, ratio, 0.0f, alpha});
}

// Emit this control's own primitives (sprite / text). Children are handled by the
// caller. `alpha` is the fully-accumulated alpha for this control.
void emitSelf(const UIControl& c, float alpha, const LayoutRect& clip, UIDrawList& out, const Localizer* loc,
              const ItemIconResolver* items, const CustomDrawFn* custom) {
    LayoutRect r = snapRect(c.rect);

    // Any other custom renderer (paper_doll_renderer, vignette, …) draws through the `custom` hook.
    // `enable_scissor_test` clips the renderer's output to its own rect (the skin-picker grid dolls).
    if (custom && c.type == ControlType::Custom && !isItemRenderer(c.customRenderer)) {
        size_t first = out.cmds.size();
        (*custom)(c, r, alpha, out.cmds);
        LayoutRect cclip = clip;
        if (c.props.is_object() && c.props.value("enable_scissor_test", false)) cclip = clipIntersect(clip, r);
        for (size_t i = first; i < out.cmds.size(); ++i) out.cmds[i].clip = cclip;
    }

    // Custom item-renderer control (a renderer whose name ends in item_renderer): draw the item's
    // icon. The resolver maps this control's bound #item_id_aux (in its bag) to an icon texture; an
    // unknown/empty item resolves to "" and draws nothing, leaving the empty slot — as an
    // empty inventory cell is. Drawn as a plain image fit (keep_ratio) into the (square) slot rect.
    if (items && c.type == ControlType::Custom && isItemRenderer(c.customRenderer)) {
        std::string tex = (*items)(c);
        if (!tex.empty()) {
            UIDrawCmd cmd;
            cmd.kind = UICmdKind::Image;
            cmd.rect = r;
            cmd.clip = clip;
            cmd.texture = std::move(tex);
            cmd.color = {1.0f, 1.0f, 1.0f, alpha};
            cmd.keepRatio = true; // the icon is square; fit (don't stretch) it into the slot
            out.cmds.push_back(std::move(cmd));
        }
    }

    if (c.type == ControlType::Custom && c.customRenderer == "progress_bar_renderer")
        emitProgressBar(c, alpha, clip, out);

    // The health bar: the health_bar nine-slice across the control, whose width the
    // controller binds (#health_bar_size → #size) in proportion to the player's health. The
    // per-frame increase/poison/damage-sliver effects (dt-animated in the renderer) are not modeled.
    if (c.type == ControlType::Custom && c.customRenderer == "health_bar_renderer" && r.w > 0.0f) {
        UIDrawCmd cmd;
        cmd.kind = UICmdKind::Nineslice;
        cmd.rect = r;
        cmd.clip = clip;
        cmd.texture = "textures/ui/9_slice/health_bar";
        cmd.nineslice = {5.0f, 0.0f, 5.0f, 0.0f}; // the bar's end caps
        cmd.color = {1.0f, 1.0f, 1.0f, alpha};
        out.cmds.push_back(std::move(cmd));
    }

    if (c.sprite && !c.sprite->texture.empty()) {
        const SpriteComponent& s = *c.sprite;
        UIDrawCmd cmd;
        cmd.rect = r;
        cmd.clip = clip;
        cmd.texture = s.texture;
        cmd.color = s.color;
        cmd.color.w *= alpha;
        if (s.uv) cmd.uv = *s.uv;
        if (s.uvSize) cmd.uvSize = *s.uvSize;
        // Plain-image fit modes (all ignored once nine-sliced). Precedence in tessOne mirrors
        // renderSprite: tiled > fill(cover) > keep_ratio(fit) > stretch.
        cmd.fill = s.fill;
        cmd.tiled = s.tiled;
        cmd.keepRatio = s.keepRatio;
        cmd.tiledScale = s.tiledScale;
        cmd.bilinear = s.bilinear; // linear sampling (soft glow/shadow, downscaled pre-render icons)
        const bool zeroMargins =
            std::all_of(s.ninesliceSize.begin(), s.ninesliceSize.end(), [](float m) { return m == 0.0f; });
        if (!s.ninesliceSize.empty() && !zeroMargins) {
            cmd.kind = UICmdKind::Nineslice;
            cmd.nineslice = ninesliceMargins(s.ninesliceSize);
        } else { // no slices (or `nineslice_size: 0`, a screen dim): a plain stretched image
            cmd.kind = UICmdKind::Image;
        }
        // #clip_ratio cuts that fraction of the image away, keeping the clip_direction side: "left"
        // keeps the left part (a bar filling rightward — the slider's progress gets 1 - value),
        // "right"/"up"/"down" likewise, "center" keeps the middle. The image is cropped, not squashed,
        // so it is a scissor on this sprite (children are not clipped).
        if (s.clipRatio > 0.0f) {
            LayoutRect keep = r;
            const float kw = r.w * (1.0f - s.clipRatio), kh = r.h * (1.0f - s.clipRatio);
            if (s.clipDirection == "right") {
                keep.x += r.w - kw;
                keep.w = kw;
            } else if (s.clipDirection == "up") keep.h = kh;
            else if (s.clipDirection == "down") {
                keep.y += r.h - kh;
                keep.h = kh;
            } else if (s.clipDirection == "center") {
                keep.x += (r.w - kw) * 0.5f;
                keep.w = kw;
            } else keep.w = kw; // "left" (and the default)
            keep.solved = true;
            cmd.clip = clip.solved ? clipIntersect(clip, keep) : keep;
        }
        out.cmds.push_back(std::move(cmd));
    }

    if (c.text) {
        const TextComponent& t = *c.text;
        std::string display = resolveText(c, t.text, loc); // bind "#ref" from the bag, then localize
        if (display.empty()) return;
        UIDrawCmd cmd;
        cmd.kind = UICmdKind::Text;
        cmd.rect = r;
        cmd.clip = clip;
        cmd.text = std::move(display);
        cmd.color = t.color;
        cmd.color.w *= alpha;
        cmd.fontScale = t.fontScaleFactor;
        cmd.overrideHeight = t.overrideHeight;
        cmd.shadowColor = t.shadowColor;
        cmd.shadowOffset = t.shadowOffset;
        cmd.fontType = t.fontType;
        cmd.fontSize = t.fontSize;
        cmd.shadow = t.shadow;
        cmd.alignment = alignFromString(t.textAlignment);
        cmd.wrapWidth = t.wrapWidth;
        cmd.hideHyphen = t.hideHyphen;
        if (t.animateText) cmd.revealBytes = static_cast<long long>(t.shownBytes);
        out.cmds.push_back(std::move(cmd));
    }
}

// A graph's connections: for each visible item, a line
// from its centre to every item its #graph_connections names, `connectionSize` px thick — the
// connection template's fill in the item's #line_color, with the template's own children (the offset
// shadow line) under it.
void emitGraphConnections(const UIControl& g, float alpha, const LayoutRect& clip, int layer, UIDrawList& out) {
    if (!g.grid || g.grid->connectionSize <= 0.0f) return;
    const float thick = g.grid->connectionSize;
    const UIControl* tmpl = g.grid->connection.get();
    auto colorOf = [](const PropertyBag::Value* v, Vec4 def) {
        if (v && v->is_array() && v->size() >= 3)
            return Vec4{(*v)[0].get<float>(), (*v)[1].get<float>(), (*v)[2].get<float>(),
                        v->size() >= 4 ? (*v)[3].get<float>() : 1.0f};
        return def;
    };
    auto centre = [](const UIControl& c) { return Vec2{c.rect.x + c.rect.w * 0.5f, c.rect.y + c.rect.h * 0.5f}; };
    auto line = [&](Vec2 a, Vec2 b, Vec2 off, Vec4 color, int z) {
        const float dx = b.x - a.x, dy = b.y - a.y, len = std::sqrt(dx * dx + dy * dy);
        if (len < 0.5f) return;
        UIDrawCmd cmd;
        cmd.kind = UICmdKind::FillRect;
        cmd.rect = {(a.x + b.x) * 0.5f - len * 0.5f + off.x, (a.y + b.y) * 0.5f - thick * 0.5f + off.y, len, thick,
                    true};
        cmd.rotationDeg = std::atan2(dy, dx) * (180.0f / std::numbers::pi_v<float>);
        cmd.color = color;
        cmd.clip = clip;
        cmd.layer = z;
        out.cmds.push_back(cmd);
    };
    for (const UIControl& from : g.children) {
        if (!from.common.visible || !from.rect.solved) continue;
        const PropertyBag::Value* links = from.bag.get("#graph_connections");
        if (!links) links = from.collectionItem.get("#graph_connections");
        if (!links || !links->is_array()) continue;
        Vec4 color = colorOf(from.collectionItem.get("#line_color"), {1, 1, 1, 1});
        if (tmpl && tmpl->sprite)
            color = {color.x * tmpl->sprite->color.x, color.y * tmpl->sprite->color.y, color.z * tmpl->sprite->color.z,
                     color.w};
        for (const auto& l : *links) {
            if (!l.is_number_integer()) continue;
            const int to = l.get<int>();
            if (to < 0 || to >= static_cast<int>(g.children.size())) continue;
            const UIControl& dst = g.children[static_cast<size_t>(to)];
            if (!dst.common.visible || !dst.rect.solved) continue;
            if (tmpl)
                for (const UIControl& sh : tmpl->children) { // the shadow line(s): offset, colour, alpha
                    if (!sh.sprite) continue;
                    const Vec2 off{sh.layout.offset.x.value, sh.layout.offset.y.value};
                    Vec4 c = sh.sprite->color;
                    c.w *= sh.common.alpha * alpha;
                    line(centre(from), centre(dst), off, c, layer + sh.common.layer);
                }
            line(centre(from), centre(dst), {0, 0}, {color.x, color.y, color.z, color.w * alpha}, layer);
        }
    }
}

// Whether `r` lies wholly outside `clip` along x (`alongX`) or y, by at least `margin`. The renderer
// rounds its scissor to whole device pixels, so a primitive a pixel or more outside the logical clip
// can't reach it.
bool outsideClip(const LayoutRect& r, const LayoutRect& clip, float margin, bool alongX) {
    if (!clip.solved) return false;
    const bool outY = r.y + r.h + margin <= clip.y || r.y >= clip.y + clip.h + margin;
    if (!alongX) return outY;
    return outY || r.x + r.w + margin <= clip.x || r.x >= clip.x + clip.w + margin;
}

// Whether nothing this control emits itself (emitSelf) can show inside `clip`. Its primitives stay
// within its snapped rect, except a custom renderer's (drawn past it: never culled) and a label's
// glyphs: those reach past its width (unwrapped or aligned text) and, when its height isn't its
// text's, past its height. A label sized to its text is culled along y only, with its own height
// (and the shadow's offset) to spare.
bool selfClipped(const UIControl& c, const LayoutRect& clip) {
    if (!clip.solved || !c.rect.solved || c.type == ControlType::Custom) return false;
    const LayoutRect r = snapRect(c.rect);
    if (c.text) {
        if (c.layout.size.y.unit != DimUnit::Default || r.h < 8.0f) return false;
        return outsideClip(r, clip, r.h + 2.0f, false);
    }
    return outsideClip(r, clip, 1.0f, true);
}

void drawControl(const UIControl& c, float inheritedAlpha, const LayoutRect& clip, int parentLayer, UIDrawList& out,
                 const Localizer* loc, const ItemIconResolver* items, const CustomDrawFn* custom, bool cull) {
    out.controlsVisited++;
    if (!c.common.visible) return;

    float selfAlpha = inheritedAlpha * c.common.alpha;
    // Effective z accumulates down the tree (keeps negative child layers meaningful, unlike a max),
    // then buildDrawList stable-sorts the whole list by it. Emission stays in document order so the
    // sort — being stable — preserves painter's order within a layer.
    int selfLayer = parentLayer + c.common.layer;

    // Children clip to this control's rect when it clips_children.
    LayoutRect childClip = clip;
    if (c.common.clipsChildren && c.rect.solved) childClip = clipIntersect(clip, snapRect(c.rect));

    // A render transform (below) moves what this subtree emits after the fact, so culling stops here:
    // a primitive's final place isn't known while it's emitted.
    const bool scaled = c.renderScale.x != 1.0f || c.renderScale.y != 1.0f;
    const bool moved = c.renderTranslate.x != 0.0f || c.renderTranslate.y != 0.0f;
    if ((scaled || moved) && c.rect.solved) cull = false;

    size_t before = out.cmds.size();
    if (c.rect.solved && selfAlpha > 0.0001f && !(cull && selfClipped(c, clip)))
        emitSelf(c, selfAlpha, clip, out, loc, items, custom);
    for (size_t i = before; i < out.cmds.size(); ++i) {
        out.cmds[i].layer = selfLayer;
        out.cmds[i].control = &c;
    }
    if (out.cmds.size() > before) out.controlsDrawn++;
    // Children clipped to nothing draw nothing (a list row scrolled out of its view).
    if (cull && c.common.clipsChildren && c.rect.solved && (childClip.w <= 0.0f || childClip.h <= 0.0f)) return;
    if (c.type == ControlType::Graph && c.rect.solved) emitGraphConnections(c, selfAlpha, childClip, selfLayer, out);

    // Alpha cascades to children only when propagate_alpha is set.
    float childAlpha = c.common.propagateAlpha ? selfAlpha : inheritedAlpha;
    for (const auto& k : c.children) drawControl(k, childAlpha, childClip, selfLayer, out, loc, items, custom, cull);

    // A posed animation scale (ui_anim_manager) scales everything this subtree drew about the pivot
    // — a render transform, so layout and inherited clips are untouched. Clips the subtree made itself
    // (a sprite's clip_ratio, a descendant's clips_children) move with it, still within the inherited one.
    if ((scaled || moved) && c.rect.solved) {
        const float px = c.rect.x + c.renderPivot.x * c.rect.w;
        const float py = c.rect.y + c.renderPivot.y * c.rect.h;
        for (size_t i = before; i < out.cmds.size(); ++i) {
            LayoutRect& r = out.cmds[i].rect;
            r.x = px + (r.x - px) * c.renderScale.x + c.renderTranslate.x;
            r.y = py + (r.y - py) * c.renderScale.y + c.renderTranslate.y;
            r.w *= c.renderScale.x;
            r.h *= c.renderScale.y;
            out.cmds[i].scaleMul *= c.renderScale.y;
            out.cmds[i].wrapWidth *= c.renderScale.x;
            LayoutRect& k = out.cmds[i].clip;
            if (k.solved && !(clip.solved && k.x == clip.x && k.y == clip.y && k.w == clip.w && k.h == clip.h)) {
                k.x = px + (k.x - px) * c.renderScale.x + c.renderTranslate.x;
                k.y = py + (k.y - py) * c.renderScale.y + c.renderTranslate.y;
                k.w *= c.renderScale.x;
                k.h *= c.renderScale.y;
                k = clipIntersect(clip, k);
            }
            for (UIVertex& v : out.cmds[i].mesh) { // a custom renderer's pre-projected triangles
                v.x = px + (v.x - px) * c.renderScale.x + c.renderTranslate.x;
                v.y = py + (v.y - py) * c.renderScale.y + c.renderTranslate.y;
            }
        }
    }
}

// --- tessellation helpers -----------------------------------------------------------

void pushQuad(std::vector<UIVertex>& v, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1,
              const Vec4& cTL, const Vec4& cTR, const Vec4& cBR, const Vec4& cBL) {
    auto vert = [&](float x, float y, float u, float vv, const Vec4& c) {
        v.push_back({x, y, u, vv, c.x, c.y, c.z, c.w});
    };
    // Two triangles: (TL,TR,BR) + (TL,BR,BL). Cull is off for the UI pass, so winding
    // is immaterial.
    vert(x0, y0, u0, v0, cTL);
    vert(x1, y0, u1, v0, cTR);
    vert(x1, y1, u1, v1, cBR);
    vert(x0, y0, u0, v0, cTL);
    vert(x1, y1, u1, v1, cBR);
    vert(x0, y1, u0, v1, cBL);
}

void tessOne(const UIDrawCmd& c, const TexSizeFn& texSize, std::vector<UIVertex>& verts, std::string& batchTex) {
    const LayoutRect& r = c.rect;
    float x0 = r.x, y0 = r.y, x1 = r.x + r.w, y1 = r.y + r.h;

    switch (c.kind) {
    case UICmdKind::FillRect:
        batchTex.clear();
        pushQuad(verts, x0, y0, x1, y1, 0, 0, 0, 0, c.color, c.color, c.color, c.color);
        break;
    case UICmdKind::Gradient: {
        batchTex.clear();
        const Vec4& a = c.color;      // top / left
        const Vec4& b = c.color2;     // bottom / right
        if (c.gradientVertical) pushQuad(verts, x0, y0, x1, y1, 0, 0, 0, 0, a, a, b, b);
        else pushQuad(verts, x0, y0, x1, y1, 0, 0, 0, 0, a, b, b, a);
        break;
    }
    case UICmdKind::Image: {
        float tw = 1, th = 1;
        bool known = texSize(c.texture, tw, th);
        batchTex = c.texture; // unknown: the whole texture, which the renderer shows as missing

        // `tiled` repeats the source at native size over the rect (highest precedence after
        // nine-slice). Falls through to a stretched draw if the tile grid would be too large.
        if (known && c.tiled) {
            std::vector<UIDrawCmd> tiles = expandTiled(c, tw, th);
            if (!tiles.empty()) {
                for (const UIDrawCmd& t : tiles) {
                    float tx1 = t.rect.x + t.rect.w, ty1 = t.rect.y + t.rect.h;
                    float tu0 = t.uv.x / tw, tv0 = t.uv.y / th;
                    float tu1 = (t.uv.x + t.uvSize.x) / tw, tv1 = (t.uv.y + t.uvSize.y) / th;
                    pushQuad(verts, t.rect.x, t.rect.y, tx1, ty1, tu0, tv0, tu1, tv1, c.color, c.color, c.color,
                             c.color);
                }
                break;
            }
        }

        // Destination (full rect unless keep_ratio shrinks it) and source UV sub-rect.
        float dx0 = x0, dy0 = y0, dx1 = x1, dy1 = y1;
        float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
        if (known && c.fill && r.w > 0 && r.h > 0) {
            // `fill` = scale-to-cover: crop the source sub-rect (the sprite's uv/uv_size, else the
            // whole texture) to the destination's aspect, centred, so the texture covers the rect
            // without distortion. Plain images stretch, fill crops to cover.
            float su = c.uv.x, sv = c.uv.y;
            float sw = (c.uvSize.x != 0 || c.uvSize.y != 0) ? c.uvSize.x : tw;
            float sh = (c.uvSize.x != 0 || c.uvSize.y != 0) ? c.uvSize.y : th;
            if (sw > 0 && sh > 0) {
                float destA = r.w / r.h, srcA = sw / sh;
                if (destA < srcA) { // dest narrower than source → crop width
                    float cw = sh * destA;
                    su += (sw - cw) * 0.5f;
                    sw = cw;
                } else if (destA > srcA) { // dest wider → crop height
                    float ch = sw / destA;
                    sv += (sh - ch) * 0.5f;
                    sh = ch;
                }
                u0 = su / tw;
                v0 = sv / th;
                u1 = (su + sw) / tw;
                v1 = (sv + sh) / th;
            }
        } else if (known && c.keepRatio && r.w > 0 && r.h > 0) {
            // `keep_ratio` = scale-to-fit (contain): shrink + centre the DESTINATION rect to the
            // source's aspect (letterbox), drawing the whole source. the default for plain images
            // (renderSprite keep_ratio branch); the opposite of fill, which crops the source.
            float sw = (c.uvSize.x != 0 || c.uvSize.y != 0) ? c.uvSize.x : tw;
            float sh = (c.uvSize.x != 0 || c.uvSize.y != 0) ? c.uvSize.y : th;
            if (sw > 0 && sh > 0) {
                float scale = std::min(r.w / sw, r.h / sh);
                float dw = scale * sw, dh = scale * sh;
                dx0 = r.x + (r.w - dw) * 0.5f;
                dy0 = r.y + (r.h - dh) * 0.5f;
                dx1 = dx0 + dw;
                dy1 = dy0 + dh;
            }
            if (c.uvSize.x != 0 || c.uvSize.y != 0) {
                u0 = c.uv.x / tw;
                v0 = c.uv.y / th;
                u1 = (c.uv.x + sw) / tw;
                v1 = (c.uv.y + sh) / th;
            } else {
                u0 = c.uv.x / tw;
                v0 = c.uv.y / th;
            }
        } else if (known && (c.uvSize.x != 0 || c.uvSize.y != 0)) {
            u0 = c.uv.x / tw;
            v0 = c.uv.y / th;
            u1 = (c.uv.x + c.uvSize.x) / tw;
            v1 = (c.uv.y + c.uvSize.y) / th;
        } else if (known && (c.uv.x != 0 || c.uv.y != 0)) {
            u0 = c.uv.x / tw;
            v0 = c.uv.y / th;
        }
        pushQuad(verts, dx0, dy0, dx1, dy1, u0, v0, u1, v1, c.color, c.color, c.color, c.color);
        break;
    }
    case UICmdKind::Nineslice: {
        float tw = 1, th = 1;
        if (!texSize(c.texture, tw, th)) { // unknown size => can't slice; the whole texture (missing)
            batchTex = c.texture;
            pushQuad(verts, x0, y0, x1, y1, 0, 0, 1, 1, c.color, c.color, c.color, c.color);
            break;
        }
        batchTex = c.texture;
        for (const UIDrawCmd& patch : expandNineslice(c, tw, th)) {
            float px0 = patch.rect.x, py0 = patch.rect.y;
            float px1 = patch.rect.x + patch.rect.w, py1 = patch.rect.y + patch.rect.h;
            float u0 = patch.uv.x / tw, v0 = patch.uv.y / th;
            float u1 = (patch.uv.x + patch.uvSize.x) / tw, v1 = (patch.uv.y + patch.uvSize.y) / th;
            pushQuad(verts, px0, py0, px1, py1, u0, v0, u1, v1, c.color, c.color, c.color, c.color);
        }
        break;
    }
    case UICmdKind::Mesh: {
        // Already projected + sorted by the custom renderer: pass the triangles straight through. An
        // unknown texture draws as missing, like Image.
        batchTex = c.texture;
        size_t n = c.mesh.size() - c.mesh.size() % 3;
        verts.insert(verts.end(), c.mesh.begin(), c.mesh.begin() + static_cast<std::ptrdiff_t>(n));
        break;
    }
    case UICmdKind::Text:
        // Glyph quads need a Font atlas — handled by the GPU-side font
        // provider in a later step; nothing to tessellate here.
        batchTex.clear();
        break;
    }
}

} // namespace

// SpriteComponent nineslice_size -> margins [l,t,r,b]. Bedrock accepts a scalar
// (uniform), [x,y] (x=l/r, y=t/b) or [l,t,r,b] (the game handles the scalar and
// the 4-array; the 2-form is the documented JSON-UI shorthand).
std::array<float, 4> ninesliceMargins(const std::vector<float>& v) {
    if (v.size() == 1) return {{v[0], v[0], v[0], v[0]}};
    if (v.size() == 2) return {{v[0], v[1], v[0], v[1]}};
    if (v.size() >= 4) return {{v[0], v[1], v[2], v[3]}};
    return {{0, 0, 0, 0}};
}

Vec2 measureLabel(const UIControl& c, const IFont& lib, const Localizer* loc, float wrapWidth) {
    if (c.type != ControlType::Label || !c.text) return {0.0f, 0.0f};
    std::string s = resolveText(c, c.text->text, loc); // same resolution the draw path uses
    if (s.empty()) return {0.0f, 0.0f};
    const IFont& font = lib.forType(c.text->fontType);
    float scale = textScale(font, c.text->fontSize, c.text->fontScaleFactor, c.text->overrideHeight);
    if (scale <= 0.0f) scale = 1.0f;
    std::vector<std::string> lines = wrapText(font, s, wrapWidth, scale, c.text->hideHyphen);
    if (lines.empty()) return {0.0f, 0.0f};
    float w = 0.0f;
    for (const std::string& l : lines) w = std::max(w, font.measure(hasFormatting(l) ? stripFormatting(l) : l));
    float h = font.lineHeight() + font.wrapHeight() * static_cast<float>(lines.size() - 1);
    return {w * scale, h * scale};
}

std::vector<UIDrawCmd> expandNineslice(const UIDrawCmd& c, float texW, float texH) {
    std::vector<UIDrawCmd> out;
    // Source sub-rect (whole texture unless the sprite carries a uv/uv_size atlas rect).
    float su = c.uv.x, sv = c.uv.y;
    float sw = (c.uvSize.x != 0 || c.uvSize.y != 0) ? c.uvSize.x : texW;
    float sh = (c.uvSize.x != 0 || c.uvSize.y != 0) ? c.uvSize.y : texH;

    float ml = c.nineslice[0], mt = c.nineslice[1], mr = c.nineslice[2], mb = c.nineslice[3];
    // Clamp margins so opposite pairs never exceed the source / destination extent.
    if (ml + mr > sw) {
        float k = sw / (ml + mr);
        ml *= k;
        mr *= k;
    }
    if (mt + mb > sh) {
        float k = sh / (mt + mb);
        mt *= k;
        mb *= k;
    }

    // Column/row break points: destination (pixels) and source (texture pixels).
    const float dx[4] = {c.rect.x, c.rect.x + ml, c.rect.x + c.rect.w - mr, c.rect.x + c.rect.w};
    const float dy[4] = {c.rect.y, c.rect.y + mt, c.rect.y + c.rect.h - mb, c.rect.y + c.rect.h};
    const float sx[4] = {su, su + ml, su + sw - mr, su + sw};
    const float sy[4] = {sv, sv + mt, sv + sh - mb, sv + sh};

    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            float dw = dx[col + 1] - dx[col], dh = dy[row + 1] - dy[row];
            float cw = sx[col + 1] - sx[col], ch = sy[row + 1] - sy[row];
            if (dw <= 0 || dh <= 0) continue; // collapsed on screen
            float u = sx[col], v = sy[row];
            // Margins that meet in the source (Black: 2x2 with nineslice_size 1) leave a zero-width
            // middle that still has to fill the screen space between them: stretch the texel at
            // the seam rather than drop the patch (which left only the four corner pixels).
            if (cw <= 0) {
                u = std::max(su, sx[col] - 0.5f);
                cw = 1e-3f;
            }
            if (ch <= 0) {
                v = std::max(sv, sy[row] - 0.5f);
                ch = 1e-3f;
            }
            UIDrawCmd p;
            p.kind = UICmdKind::Image;
            p.texture = c.texture;
            p.color = c.color;
            p.clip = c.clip;
            p.bilinear = c.bilinear;
            p.rect = {dx[col], dy[row], dw, dh, true};
            p.uv = {u, v};
            p.uvSize = {cw, ch};
            out.push_back(std::move(p));
        }
    }
    return out;
}

static void applyNineSliceRec(UIControl& c, const NineSliceMetaFn& meta) {
    if (c.sprite && !c.sprite->texture.empty() && c.sprite->ninesliceSize.empty()) {
        std::vector<float> ns;
        if (meta(c.sprite->texture, ns) && !ns.empty()) c.sprite->ninesliceSize = std::move(ns);
    }
    for (UIControl& ch : c.children) applyNineSliceRec(ch, meta);
}

void applyTextureNineSlice(UIControl& root, const NineSliceMetaFn& meta) {
    if (meta) applyNineSliceRec(root, meta);
}

static void applyFlipBookRec(UIControl& c, const FlipBookMetaFn& flip, const TexSizeFn& texSize) {
    if (c.sprite && !c.sprite->texture.empty() && !c.sprite->uv) {
        int frames = 0;
        float fw = 0, fh = 0;
        if (flip(c.sprite->texture, frames, fw, fh) && frames > 0 && fw > 0 && fh > 0) {
            float tw = fw, th = fh;
            if (texSize) texSize(c.sprite->texture, tw, th); // atlas PNG size → column count
            int cols = std::max(1, static_cast<int>(std::lround(tw / fw)));
            // #animation_percent (default 0 = first frame) selects the frame; the compass heading
            // feeds this (0 = north). floor(pct * N), clamped to the last frame at pct == 1.
            float pct = c.sprite->animationPercent.value_or(0.0f);
            pct = std::clamp(pct, 0.0f, 1.0f);
            int frame = std::min(static_cast<int>(pct * frames), frames - 1);
            int col = frame % cols, row = frame / cols;
            c.sprite->uv = Vec2{col * fw, row * fh};
            c.sprite->uvSize = Vec2{fw, fh};
        }
    }
    for (UIControl& ch : c.children) applyFlipBookRec(ch, flip, texSize);
}

void applyFlipBookFrames(UIControl& root, const FlipBookMetaFn& flip, const TexSizeFn& texSize) {
    if (flip) applyFlipBookRec(root, flip, texSize);
}

std::vector<UIDrawCmd> expandTiled(const UIDrawCmd& c, float texW, float texH) {
    std::vector<UIDrawCmd> out;
    // Source sub-rect (the sprite's uv/uv_size, else the whole texture), in texture pixels.
    float su = c.uv.x, sv = c.uv.y;
    float sw = (c.uvSize.x != 0 || c.uvSize.y != 0) ? c.uvSize.x : texW;
    float sh = (c.uvSize.x != 0 || c.uvSize.y != 0) ? c.uvSize.y : texH;
    // One tile covers tiledScale × source pixels of the destination.
    float tileW = c.tiledScale.x * sw, tileH = c.tiledScale.y * sh;
    if (tileW <= 0 || tileH <= 0 || c.rect.w <= 0 || c.rect.h <= 0) return out;
    // Guard against a pathological grid (tiny source over a large rect); caller falls back.
    const float kMaxPerAxis = 1024.0f;
    if (c.rect.w / tileW > kMaxPerAxis || c.rect.h / tileH > kMaxPerAxis) return out;

    const float rr = c.rect.x + c.rect.w, rb = c.rect.y + c.rect.h;
    for (float x = c.rect.x; x < rr; x += tileW) {
        float fracX = std::min((rr - x) / tileW, 1.0f);
        for (float y = c.rect.y; y < rb; y += tileH) {
            float fracY = std::min((rb - y) / tileH, 1.0f);
            UIDrawCmd p;
            p.kind = UICmdKind::Image;
            p.texture = c.texture;
            p.color = c.color;
            p.clip = c.clip;
            p.bilinear = c.bilinear;
            p.rect = {x, y, fracX * tileW, fracY * tileH, true};
            p.uv = {su, sv};
            p.uvSize = {sw * fracX, sh * fracY};
            out.push_back(std::move(p));
        }
    }
    return out;
}

UIDrawList buildDrawList(const UIControl& root, const Localizer* loc, const ItemIconResolver* items,
                         const CustomDrawFn* custom, bool cull) {
    UIDrawList list;
    LayoutRect noClip; // solved == false
    drawControl(root, 1.0f, noClip, 0, list, loc, items, custom, cull);
    // Global, stable sort by effective layer: within a layer document/painter order is preserved;
    // across layers a higher-`layer` control draws last (on top), wherever it sits in the tree.
    std::stable_sort(list.cmds.begin(), list.cmds.end(),
                     [](const UIDrawCmd& a, const UIDrawCmd& b) { return a.layer < b.layer; });
    return list;
}

namespace {

bool sameRect(const LayoutRect& a, const LayoutRect& b) {
    return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h && a.solved == b.solved;
}
bool sameVec2(const Vec2& a, const Vec2& b) { return a.x == b.x && a.y == b.y; }
bool sameVec4(const Vec4& a, const Vec4& b) { return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w; }

bool sameCmd(const UIDrawCmd& a, const UIDrawCmd& b) {
    if (a.kind != b.kind || !sameRect(a.rect, b.rect) || !sameVec4(a.color, b.color) || a.texture != b.texture ||
        !sameVec2(a.uv, b.uv) || !sameVec2(a.uvSize, b.uvSize) || a.nineslice != b.nineslice || a.fill != b.fill ||
        a.tiled != b.tiled || a.keepRatio != b.keepRatio || !sameVec2(a.tiledScale, b.tiledScale) ||
        !sameVec4(a.color2, b.color2) || a.gradientVertical != b.gradientVertical || a.text != b.text ||
        a.fontScale != b.fontScale || a.overrideHeight != b.overrideHeight || a.scaleMul != b.scaleMul ||
        a.rotationDeg != b.rotationDeg || a.hasRotationPivot != b.hasRotationPivot ||
        !sameVec2(a.rotationPivot, b.rotationPivot) || a.alignment != b.alignment || a.shadow != b.shadow ||
        !sameVec4(a.shadowColor, b.shadowColor) || !sameVec2(a.shadowOffset, b.shadowOffset) ||
        a.fontType != b.fontType || a.fontSize != b.fontSize || a.wrapWidth != b.wrapWidth ||
        a.revealBytes != b.revealBytes || a.hideHyphen != b.hideHyphen || !sameRect(a.clip, b.clip) ||
        a.bilinear != b.bilinear || a.textSmooth != b.textSmooth || a.layer != b.layer || a.blend != b.blend ||
        a.depthTest != b.depthTest || a.depthWrite != b.depthWrite || a.mesh.size() != b.mesh.size())
        return false;
    for (size_t i = 0; i < a.mesh.size(); ++i) {
        const UIVertex &p = a.mesh[i], &q = b.mesh[i];
        if (p.x != q.x || p.y != q.y || p.u != q.u || p.v != q.v || p.r != q.r || p.g != q.g || p.b != q.b ||
            p.a != q.a || p.z != q.z)
            return false;
    }
    return true;
}

} // namespace

bool sameDrawing(const UIDrawList& a, const UIDrawList& b) {
    if (a.cmds.size() != b.cmds.size()) return false;
    for (size_t i = 0; i < a.cmds.size(); ++i)
        if (!sameCmd(a.cmds[i], b.cmds[i])) return false;
    return true;
}

UIMesh tessellate(const UIDrawList& list, const TexSizeFn& texSize, const IFont* font) {
    UIMesh mesh;
    bool haveBatch = false;

    // Tessellate one already-expanded command (fill/image/nineslice/gradient) into the
    // mesh, merging it into the current batch when the texture + clip match. `turn` is the rotation
    // (degrees clockwise) about `pivot` — a text's glyphs turn about the whole text box.
    auto append = [&](const UIDrawCmd& c, float turn, Vec2 pivot) {
        std::vector<UIVertex> verts;
        std::string batchTex;
        tessOne(c, texSize, verts, batchTex);
        if (verts.empty()) return;
        // A premultiplied image (an offscreen view) is tinted premultiplied too: its colour scales with
        // the alpha, or a fade (alpha < 1, rgb kept) would add the image's full colour over the UI
        // behind it under the src + dst·(1 − src.a) blend — a white flash as a screen fades out.
        if (c.blend == UIMeshBlend::Premultiplied)
            for (UIVertex& v : verts) {
                v.r *= v.a;
                v.g *= v.a;
                v.b *= v.a;
            }
        if (turn != 0.0f) {
            const float a = turn * std::numbers::pi_v<float> / 180.0f, cs = std::cos(a), sn = std::sin(a);
            for (UIVertex& v : verts) {
                const float dx = v.x - pivot.x, dy = v.y - pivot.y; // y down: +angle turns clockwise
                v.x = pivot.x + dx * cs - dy * sn;
                v.y = pivot.y + dx * sn + dy * cs;
            }
        }
        bool merge = haveBatch;
        if (merge) {
            const UIBatch& b = mesh.batches.back();
            bool sameTex = b.texture == batchTex;
            bool sameClip =
                (b.clip.solved == c.clip.solved) && (!c.clip.solved || (b.clip.x == c.clip.x && b.clip.y == c.clip.y &&
                                                                        b.clip.w == c.clip.w && b.clip.h == c.clip.h));
            merge = sameTex && sameClip && b.bilinear == c.bilinear && b.textSmooth == c.textSmooth &&
                    b.blend == c.blend && b.depthTest == c.depthTest && b.depthWrite == c.depthWrite;
        }
        if (!merge) {
            UIBatch b;
            b.texture = batchTex;
            b.clip = c.clip;
            b.first = static_cast<uint32_t>(mesh.vertices.size());
            b.count = 0;
            b.bilinear = c.bilinear;
            b.textSmooth = c.textSmooth;
            b.blend = c.blend;
            b.depthTest = c.depthTest;
            b.depthWrite = c.depthWrite;
            mesh.batches.push_back(std::move(b));
            haveBatch = true;
        }
        mesh.batches.back().count += static_cast<uint32_t>(verts.size());
        mesh.vertices.insert(mesh.vertices.end(), verts.begin(), verts.end());
    };

    for (const UIDrawCmd& c : list.cmds) {
        const Vec2 centre =
            c.hasRotationPivot ? c.rotationPivot : Vec2{c.rect.x + c.rect.w * 0.5f, c.rect.y + c.rect.h * 0.5f};
        if (c.kind == UICmdKind::Text) {
            for (const UIDrawCmd& g : expandText(c, font)) append(g, c.rotationDeg, centre);
        } else {
            append(c, c.rotationDeg, centre);
        }
    }
    return mesh;
}

namespace {

float g_textCarry = 0.0f; // animated text's carried time (one for every label)

void animateTexts(UIControl& c, float dt, const Localizer* loc, std::vector<LabelSound>& out) {
    if (!c.common.visible) return;
    if (c.text && c.text->animateText && c.text->perCharacterDelay > 0.0f) {
        TextComponent& t = *c.text;
        const std::string shown = resolveText(c, t.text, loc);
        if (shown != t.animatedText) { // a new text types out from the start
            t.animatedText = shown;
            t.shownBytes = 0;
        }
        if (t.shownBytes < shown.size()) { // isTextDoneAnimating
            const float steps = (g_textCarry + dt) / t.perCharacterDelay;
            const int n = static_cast<int>(steps);
            t.shownBytes += static_cast<size_t>(std::max(n, 0));
            g_textCarry = (g_textCarry + dt) - static_cast<float>(n) * t.perCharacterDelay;
            if (n > 0) {
                const std::string name = c.props.value("sound_name", std::string());
                if (!name.empty())
                    out.push_back({name, c.props.value("sound_volume", 1.0f), c.props.value("sound_pitch", 1.0f)});
            }
        }
    }
    for (UIControl& k : c.children) animateTexts(k, dt, loc, out);
}

} // namespace

std::vector<LabelSound> updateAnimatedText(UIControl& root, float dt, const Localizer* loc) {
    std::vector<LabelSound> out;
    animateTexts(root, dt, loc, out);
    return out;
}

} // namespace brera
