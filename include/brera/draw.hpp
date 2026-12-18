// JSON-UI draw layer. Turns a laid-out UIControl tree (rects from the layout
// solver) into an ordered list of 2D draw primitives, then tessellates that into a
// GPU-ready triangle mesh. This is the renderer-agnostic half of the
// pass: it mirrors the engine's UI draw surface
// without touching the GPU, so
// it is unit-testable like the rest of the stack. A GPU host consumes the UIMesh; that lives with the host, not here.
//
// The primitive set (all there is):
//   fill rectangle   -> solid quad
//   draw image       -> textured quad, UV sub-rect / tex-size
//   draw nine-slice  -> 9 image patches from margins
//   draw rectangle   -> an outline, 4 fills
//   fill gradient    -> two-colour quad
//   draw text        -> a text run (glyph quads via the font)
// There is NO rounded-rect/circle/SDF primitive: rounded corners are nine-slice
// sprites. Every quad is pixel-snapped (position floor-aligned, size ceil-aligned)
// and optionally clipped.
#pragma once
#include "brera/base.hpp"
#include "brera/control.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace brera {
class Localizer; // the string table label text is translated through (optional)
}

namespace brera {

struct IFont; // font.hpp — supplies glyph quads for Text commands during tessellation

enum class UICmdKind : uint8_t {
    FillRect,   // Solid-colour quad
    Image,      // Textured quad (UV sub-rect)
    Nineslice,  // 9-patch sprite
    Gradient,   // Two-colour quad
    Text,       // A text run (glyphs via Font)
    Mesh,       // a custom renderer's pre-projected textured triangles (paperdoll / vignette actor)
};

// The engine's UI vertex: position + UV + colour.
struct UIVertex {
    float x, y;        // logical pixels, top-left origin
    float u, v;        // texture coords 0..1 (0,0 for solid fills)
    float r, g, b, a;  // colour, alpha folded in
    float z = 0.0f;    // Mesh only: depth 0 (near) .. 1 (far) for depth-tested meshes; 0 elsewhere
};

// How a Mesh command is blended and depth-tested (a custom renderer's 3D scene in the UI pass).
enum class UIMeshBlend : uint8_t {
    Alpha,    // standard alpha blend
    Additive, // src·alpha + dst (the particle effects)
    // src + dst·(1 − src.a): an Image whose texels are premultiplied — a 3D view rendered offscreen
    // over a transparent clear (UIViewRequest). Its colour must be premultiplied too ({a, a, a, a}).
    Premultiplied,
};

// One 2D primitive in draw (painter) order. `color.w` already has the inherited alpha
// folded in. Fields not relevant to `kind` keep their defaults.
struct UIDrawCmd {
    UICmdKind kind = UICmdKind::FillRect;
    LayoutRect rect;                 // destination, pixel-snapped (top-left origin)
    Vec4 color{1, 1, 1, 1};          // fill / tint / text colour (alpha folded in)

    // Image / Nineslice
    std::string texture;             // pack-relative path, no extension
    Vec2 uv{0, 0};                   // source origin, texture pixels (whole tex if uvSize==0)
    Vec2 uvSize{0, 0};               // source size, texture pixels
    std::array<float, 4> nineslice{{0, 0, 0, 0}}; // margins l,t,r,b (Nineslice only)
    bool fill = false;               // Image only: scale-to-cover (crop source to dest aspect)
    bool tiled = false;              // Image only: repeat the source at native size (× tiledScale)
    bool keepRatio = false;          // Image only: scale-to-fit (letterbox, preserve aspect)
    Vec2 tiledScale{1, 1};           // Image+tiled: per-axis tile-size multiplier (× source size)

    // Gradient
    Vec4 color2{1, 1, 1, 1};         // second stop
    bool gradientVertical = true;    // top->bottom vs left->right

    // Text
    std::string text;
    float fontScale = 1.0f;          // font_scale_factor
    int overrideHeight = 0;          // override_height (0 = use font_size × fontScale)
    float scaleMul = 1.0f;           // render-transform scale on top (a posed animation scale)
    // Clockwise rotation in degrees about the rect's centre (a UI animation layer's rotation): applied
    // to the tessellated vertices, so images, nine-slices, fills and text all turn.
    float rotationDeg = 0.0f;
    bool hasRotationPivot = false;   // turn about rotationPivot instead (a text's anchor point)
    Vec2 rotationPivot{0, 0};
    int alignment = 0;               // alignment: 0 left, 1 right, 2 center
    bool shadow = false;
    Vec4 shadowColor{0, 0, 0, 1};
    Vec2 shadowOffset{0.65f, 0.65f};
    std::string fontType, fontSize;
    float wrapWidth = 32767.0f;      // word-wrap width in px (32767 = none); lines split at tessellation
    long long revealBytes = -1;      // an animated text: only its first bytes are drawn (-1 = all), laid out whole
    bool hideHyphen = false;         // no '-' where a too-long word is chopped across lines

    // Clip (scissor). clip.solved == true => clip drawing to this rect.
    LayoutRect clip;

    // Image only: sample with linear filtering (the `bilinear` sprite flag) instead of the default
    // nearest-mag sampler — soft glow/soft-shadow sprites and downscaled pre-rendered icons.
    bool bilinear = false;
    // Image only: a TrueType glyph — drawn with the `ui_text_smooth` material (its alpha ramp
    // sharpened by text.fragment's SMOOTH smoothstep).
    bool textSmooth = false;

    // Effective z-order: the control's `layer` accumulated down the tree (parent + own). The final
    // draw list is stable-sorted by this, so a deep high-`layer` control (e.g. the nav button icon
    // at content-layer 1, or a notification at layer 200) draws over a shallower low-`layer` one
    // regardless of document order — the engine's global layering, not a per-sibling reorder.
    int layer = 0;

    // The control that drew it (valid while its tree is): what a control actually draws, which can lie
    // outside its rect (a custom renderer's hearts drawn from a 1x1 control).
    const UIControl* control = nullptr;

    // Mesh only: a triangle list already projected into logical UI pixels and depth-sorted back to
    // front (there is no UI depth buffer), textured by `texture` (texture coords 0..1). The engine
    // draws actors straight into the UI pass with a UI-space matrix stack,
    // so a pre-projected mesh is the faithful equivalent; both backends rasterize it unchanged.
    std::vector<UIVertex> mesh;
    // Mesh only: blend mode, and depth testing against the other depth-tested meshes of the frame
    // (the UI pass's depth is cleared before the first). `depthWrite` lets opaque geometry occlude;
    // translucent particles test but don't write. Without a depth buffer the painter order stands.
    UIMeshBlend blend = UIMeshBlend::Alpha;
    bool depthTest = false;
    bool depthWrite = false;
};

struct UIDrawList {
    std::vector<UIDrawCmd> cmds;
    size_t controlsVisited = 0;      // controls walked
    size_t controlsDrawn = 0;        // controls that emitted >=1 primitive
};

// Texture nine-slice metadata from Bedrock's sidecar `<texture>.json`
// (`{ "nineslice_size": <scalar|[x,y]|[l,t,r,b]>, "base_size": [w,h] }`). Returns false when the
// texture has no such sidecar; on true, `ninesliceSize` is the raw nineslice_size as written. The
// margins are in base_size pixels, which for the packs' UI textures usually equals the PNG size, so the loaded
// texture size (TexSizeFn) is the correct reference for expandNineslice.
using NineSliceMetaFn = std::function<bool(const std::string& texture, std::vector<float>& ninesliceSize)>;

// A nineslice_size as written (scalar, [x,y] or [l,t,r,b]) → margins [l,t,r,b].
std::array<float, 4> ninesliceMargins(const std::vector<float>& ninesliceSize);

// Fill nine-slice margins from each textured sprite's sidecar metadata when the control JSON did
// not specify `nineslice_size` inline. Bedrock associates a UI texture's companion `.json` with the
// texture at load, so a nine-slice texture slices correctly
// even though the control that uses it only names the texture — without this a 15×15 bordered box
// drawn at 350px is stretched into a blur. Walks the whole tree; call it on the built control tree
// before buildDrawList. Sprites that already carry an inline nineslice_size are left untouched.
void applyTextureNineSlice(UIControl& root, const NineSliceMetaFn& meta);

// Flip-book (animated-texture) metadata from a UI texture's sidecar `<texture>.json`
// (`{ "animation": { "frame_count": N, "frame_size": [w,h] } }`). Returns false when the texture has
// no animation block; on true, frameCount and frameW/frameH are the sidecar's values. The frames are
// packed left-to-right, top-to-bottom in the PNG (cols = texWidth / frameW).
using FlipBookMetaFn = std::function<bool(const std::string& texture, int& frameCount, float& frameW, float& frameH)>;

// Walks a laid-out control tree depth-first in painter order (self, then children by
// `layer` then document order), honouring visible / alpha / clips_children, and emits
// the primitives a 2D pass would submit. Alpha multiplies into each
// emitted colour; it cascades to children only when propagate_alpha is set (matching
// the component flag). Controls whose rect never solved are skipped but still
// descended. Custom-renderer controls draw through the `items` / `custom` hooks below.
//
// `loc`, when given, localizes each label's text (a literal loc key or a bound string value) through
// the .lang table — an unknown key passes through unchanged, matching the engine's I18n. Null (the
// default, used by tests/viewer) draws text verbatim. An unbound "#ref" text always renders empty.
//
// `items`, when given, draws item icons for `custom` item-renderer controls (names ending in item_renderer:
// inventory_item_renderer): the resolver maps the control's bound item identity (its #item_id_aux, in
// the bag) to an icon texture, which is emitted as an image filling the control's rect. A resolver
// that returns "" (unknown / empty slot) draws nothing, as before. Null leaves all custom controls
// emitting nothing.
using ItemIconResolver = std::function<std::string(const UIControl& control)>;
//
// `custom`, when given, draws every other `custom` control (paper_doll_renderer, vignette, …): it is
// called with the control, its pixel-snapped rect and accumulated alpha, and appends draw commands
// (typically one Mesh). buildDrawList fills in each command's clip (intersected with the control's
// rect when the control sets `enable_scissor_test`) and layer. Renderers it does not handle append
// nothing — the previous behaviour.
using CustomDrawFn =
    std::function<void(const UIControl& control, const LayoutRect& rect, float alpha, std::vector<UIDrawCmd>& out)>;
// A label's sound when its typing text shows more (the control's sound_name / sound_volume / sound_pitch).
struct LabelSound {
    std::string name;
    float volume = 1.0f, pitch = 1.0f;
};
// Every visible animate_text label shows more of its text,
// floor((carry + dt) / per_character_delay) bytes, the remainder carried over (one carry for all, as in
// the engine); a label whose text changed starts over. Each label that showed more this frame plays its
// sound once, returned for the caller to play.
std::vector<LabelSound> updateAnimatedText(UIControl& root, float dt, const Localizer* loc);

//
// `cull` leaves out what can't show: a control's own primitives when they lie wholly outside the clip
// they draw in (a list row scrolled out of its view), and every descendant of a control that clips
// its children to nothing. Custom renderers, labels not sized to their text and anything under a
// render transform are never left out. What is drawn is the same either way; false (the default)
// keeps every command.
UIDrawList buildDrawList(const UIControl& root, const Localizer* loc = nullptr, const ItemIconResolver* items = nullptr,
                         const CustomDrawFn* custom = nullptr, bool cull = false);

// Whether two draw lists draw the same: every command's drawing fields equal, in order (which control
// emitted each doesn't count). Tessellating either gives the same mesh, so a host can keep the mesh it
// made for the first.
bool sameDrawing(const UIDrawList& a, const UIDrawList& b);

// Measure a label's rendered text in pixels (width, height), for layout content-sizing. Resolves the
// label's text the same way the draw path does (a "#ref" reads this control's bag, then localization)
// and applies font_scale_factor + font_size. Returns {0,0} for a non-label or an empty/unbound label.
// solveLayout uses this so a label sizes to its text — the prerequisite for correct anchoring and
// alignment (e.g. a bottom-right stack-count sitting in the slot corner instead of spilling out).
//
// `wrapWidth` word-wraps the text as the draw path will (wrapText): the result is the widest line by
// the wrapped block's height (one glyph line plus a wrap-height advance per extra line).
Vec2 measureLabel(const UIControl& c, const IFont& font, const Localizer* loc = nullptr, float wrapWidth = 32767.0f);

// Expands a Nineslice command into up to 9 Image sub-quads for a source texture of the
// given pixel size, mirroring drawNineslice's patch emission: corners at native margin
// size, edges/centre stretched. Zero-width/height patches are dropped.
std::vector<UIDrawCmd> expandNineslice(const UIDrawCmd& c, float texW, float texH);

// Expands a tiled Image command into a grid of Image sub-quads, each the source's native
// pixel size × tiledScale, repeated from the rect's top-left; the trailing row/column is
// clamped to the remaining space with a proportionally cropped source UV. Faithful to the
// engine's tiling emitter (renderSprite). Returns empty when the tile size is
// non-positive or the grid would be pathologically large (caller then falls back to stretch).
std::vector<UIDrawCmd> expandTiled(const UIDrawCmd& c, float texW, float texH);

// --- GPU-ready tessellation ---------------------------------------------------------
// A run of triangles sharing one texture + clip => one draw call.
struct UIBatch {
    std::string texture;   // empty => solid (bind the 1x1 white texel)
    LayoutRect clip;       // clip.solved => scissor to this rect
    uint32_t first = 0;    // first vertex into UIMesh::vertices (triangle list)
    uint32_t count = 0;    // vertex count (multiple of 3)
    bool bilinear = false;  // bind the linear sampler for this batch (the `bilinear` sprite flag)
    bool textSmooth = false; // TrueType glyphs: the ui_text_smooth fragment
    UIMeshBlend blend = UIMeshBlend::Alpha; // Mesh batches: blend mode
    bool depthTest = false, depthWrite = false; // Mesh batches: depth state (see UIDrawCmd)
};
struct UIMesh {
    std::vector<UIVertex> vertices;
    std::vector<UIBatch> batches;
};

// Resolve each flip-book sprite to a single frame: for a textured sprite whose texture is a flip-book
// (per `flip`) and that has no explicit uv, pick the frame from its bound #animation_percent (default
// 0) and set uv / uvSize to that frame's cell. Without this a flip-book atlas is drawn in full,
// squished into the sprite rect (the GPS compass renders as a tiny grid of all 32 frames). `texSize`
// gives the atlas PNG size, to derive the column count. Walks the whole tree; call after binding
// (so #animation_percent is resolved) and before buildDrawList.
void applyFlipBookFrames(UIControl& root, const FlipBookMetaFn& flip, const TexSizeFn& texSize);

// Resolves a draw list to a triangle-list mesh with batched draw calls, preserving
// painter order (batches only merge adjacent commands with the same texture + clip).
// Text commands expand to glyph quads via `font` (alignment + optional shadow), batched
// against the font atlas texture; when `font` is null, text is skipped.
UIMesh tessellate(const UIDrawList& list, const TexSizeFn& texSize, const IFont* font = nullptr);

} // namespace brera
