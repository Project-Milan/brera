// JSON-UI keyframe animations: the classic Bedrock `anim_type` tweens, shared by Bedrock Edition's
// screens and Minecraft Earth's (whose sequences and timelines sit on top and schedule them).
//
// A control's animated properties ("alpha": "@ns.fade", "uv": "@ns.spinner", an `anims` list) name
// typed tweens that tick every frame and write into the control, chaining one into its `next`.
// Each tween does, exactly:
//     elapsed += dt
//     t = clamp(elapsed / max(duration, eps), 0, 1)
//     value = easing(from, to, t)              // the easing both shapes t and lerps from->to
//     <write value into the control>
//     running = t < 1
// alpha writes the control's alpha; offset / size its layout (the solver turns them into motion);
// uv, color and clip the image's sprite (source-rect origin, tint, clip ratio). A flip_book never
// ends: it steps a frame every 1/fps, wraps (reversing direction when `reversible`), and shows the
// frame's cell of a grid of uv_size cells across the texture. `wait` only takes time.
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>

#include <nlohmann/json.hpp>

#include "brera/control.hpp"
#include "brera/types.hpp"

namespace brera {

// anim_type, in the format's order. `aseprite_flip_book` is newer Bedrock's (a flip book timed
// by an Aseprite export next to the texture); it is recognised but not played yet.
enum class AnimType { Alpha, Clip, Color, FlipBook, Offset, Size, Uv, Wait, AsepriteFlipBook, Unknown };

// Easing curves, by the pack's `easing` names (snake_case): linear, spring, and in / out / in_out
// of quad, cubic, quart, quint, sine, expo, circ, bounce, back and elastic.
enum class Easing {
    Linear,
    InSine,
    OutSine,
    InOutSine,
    InQuad,
    OutQuad,
    InOutQuad,
    InCubic,
    OutCubic,
    InOutCubic,
    InQuart,
    OutQuart,
    InOutQuart,
    InQuint,
    OutQuint,
    InOutQuint,
    InExpo,
    OutExpo,
    InOutExpo,
    InCirc,
    OutCirc,
    InOutCirc,
    InBounce,
    OutBounce,
    InOutBounce,
    InBack,
    OutBack,
    InOutBack,
    InElastic,
    OutElastic,
    InOutElastic,
    Spring,
};

// Parse an easing name ("out_cubic", "in_quint", "spring", …); unknown -> Linear.
Easing parseEasing(const std::string& name);

// The eased fraction of t in [0,1] (back / elastic / spring may overshoot outside [0,1]); endpoints
// 0->0, 1->1. This is the curve applied to normalized time before the from->to lerp.
float easeFraction(Easing e, float t);

// from + (to - from) * easeFraction(e, t): the value the easing returns.
float easeLerp(Easing e, float from, float to, float t);

// One layout dimension at fraction t (already eased) between two: the number and the pixel addend
// each lerp. A bare pixel side counts as 0 of the other side's unit plus its pixels ("0" -> "100%").
// Two different relative units, or fill / default, can't mix: from until the end, then to.
LayoutDim lerpLayoutDim(const LayoutDim& from, const LayoutDim& to, float t);

// A parsed keyframe animation. Its values come from the resolved def, so `from` / `to` /
// `duration` are already concrete.
struct KeyframeAnim {
    AnimType type = AnimType::Unknown;
    float duration = 0.0f;         // seconds (clamped to >= eps at tick)
    Easing easing = Easing::Linear;
    std::string next;              // qualified name of the follow-on anim (empty = end of chain)
    std::string destroyAtEnd;      // control to destroy when this anim ends (empty = none)
    bool waitUntilRendered = false; // starts only once its control is shown (it and every ancestor visible)

    // alpha
    float fromAlpha = 1.0f, toAlpha = 1.0f;
    bool scaleFromStartingAlpha = false; // multiply by the control's alpha at start

    // offset / size: layout dimensions ("50%", "100% - 4px", 12)
    LayoutVec2 fromDim{{0, DimUnit::Pixels}, {0, DimUnit::Pixels}};
    LayoutVec2 toDim{{0, DimUnit::Pixels}, {0, DimUnit::Pixels}};

    // uv (source-rect origin, pixels)
    Vec2 fromUv{0, 0}, toUv{0, 0};

    // color (rgba; alpha 1 when omitted)
    Vec4 fromColor{1, 1, 1, 1}, toColor{1, 1, 1, 1};

    // clip (the sprite's clip ratio)
    float fromClip = 0.0f, toClip = 0.0f;

    // flip_book
    float fps = 0.0f;              // frames per second (0: stays on the first frame)
    int frameCount = 1;
    bool reversible = false;       // play back the other way after each pass
    bool looping = true;           // false: one pass, then it holds its last frame and ends
};

// Parse one resolved animation def (its `anim_type` + fields) into a KeyframeAnim.
KeyframeAnim parseKeyframeAnim(const UIResolvedDef& def);
// The same, from an animation's property object.
KeyframeAnim parseKeyframeAnim(const nlohmann::json& props);

// One link of a playing chain as the tick reads it: parsed once, when the link first ticks
// (PropertyAnim::parsed), instead of on every frame.
struct ParsedAnimLink {
    KeyframeAnim def;
    std::string playEvent, resetEvent, endEvent;
};
std::shared_ptr<const ParsedAnimLink> parseAnimLink(const nlohmann::json& props);

// Advance a playing flip book by dt (at most one frame per call) and return the frame shown. A
// non-looping one sets state.finished at the end of its pass.
int stepFlipBook(const KeyframeAnim& anim, PropertyAnim::FlipBook& state, float dt);
// Where frame `frame` sits on the sprite's texture: its cell in a grid of uv_size cells (the whole
// texture when there is none) laid out row by row. Origin when the texture's size isn't known.
Vec2 flipBookUv(int frame, const SpriteComponent& sprite, const TexSizeFn& texSize);

// Advance every control's property animations (UIControl::propertyAnims) by dt and write their values
// into the controls, before layout. At the end of a chain the last value stays. `findAnim` maps a
// qualified name to its def body; `texSize` places a flip book's frames on its texture.
// UI events (play / reset / end events, broadcast to the whole screen): an animation with a
// play_event waits, keeping the control's value, until `events` carries it; its reset_event puts it
// back to its start; an animation that ends appends its end_event to `fired`.
// An animation that ends with a destroy_at_end removes the nearest control of that name (itself or an
// ancestor); a keyed factory notes the removed item's key (UIControl::destroyedKeys).
void tickPropertyAnims(UIControl& root, const std::function<const nlohmann::json*(const std::string&)>& findAnim,
                       float dt, const std::vector<std::string>& events = {}, std::vector<std::string>* fired = nullptr,
                       const TexSizeFn& texSize = {});
// The same with each animation resolved where it plays — in its control's variable scope, with the
// enclosing factory entry's data (`factoryItem`, may be null) — as the game resolves a control's anims
// ("$chat_item_lifetime", a factory's "$destroy_id"); a link's def is looked up once as it starts. This
// one also plays `anims` lists (AnimatedProperty::Any).
using ScopedAnimFn =
    std::function<nlohmann::json(const std::string& name, const UIControl& owner, const PropertyBag* factoryItem)>;
void tickPropertyAnims(UIControl& root, const ScopedAnimFn& findAnim, float dt,
                       const std::vector<std::string>& events = {}, std::vector<std::string>* fired = nullptr,
                       const TexSizeFn& texSize = {});

// Whether an animation in the tree changes it from frame to frame. A flip book on a hidden control
// (one under a hidden ancestor too) shows nothing, so doesn't count.
bool propertyAnimsPlaying(const UIControl& root);

// What the tree's animations will change on the next tick, by `dt` and hearing no UI event:
//   None      nothing (every animation has ended, waits for an event, or is a flip book on a hidden
//             control, as propertyAnimsPlaying counts them);
//   DrawOnly  only what is drawn: every one that plays animates alpha, colour, clip ratio or uv (a
//             fade, a flip book) or waits, and none ends on this tick (an end can chain to a size or
//             offset, destroy a control or fire an event) or starts on it;
//   More      anything else: a size or offset, an animation that ends or starts on this tick, or one
//             whose definition isn't known yet.
// A host that keeps a laid-out tree can, for DrawOnly, tick the animations and draw again without
// binding or laying it out.
enum class AnimChange { None, DrawOnly, More };
AnimChange propertyAnimsChange(const UIControl& root, float dt);

// The animated output of a tick, for the current frame.
struct AnimOutput {
    bool hasAlpha = false;
    float alpha = 1.0f;
    bool hasOffset = false;
    LayoutVec2 offset;
    bool hasSize = false;
    LayoutVec2 size;
    bool hasUv = false;
    Vec2 uv{0, 0};
    bool hasColor = false;
    Vec4 color{1, 1, 1, 1};
    bool hasClip = false;
    float clip = 0.0f;
    bool running = false; // t < 1 this frame
};

// One running keyframe animation: elapsed time + its def (flip books excepted: stepFlipBook).
class RunningAnim {
public:
    explicit RunningAnim(const KeyframeAnim& def) : mDef(&def) {}

    // Advance by dt and compute this frame's output. `startAlpha` is the control's alpha when
    // the anim began (used by scale_from_starting_alpha). `running` is false once t reaches 1.
    AnimOutput tick(float startAlpha, float dt);

    const KeyframeAnim& def() const { return *mDef; }
    float elapsed() const { return mElapsed; }
    bool finished() const { return mFinished; }

private:
    const KeyframeAnim* mDef;
    float mElapsed = 0.0f;
    bool mFinished = false;
};

// Per-control keyframe animator for animations started from code (a sequence's commands): plays a
// chain of keyframe animations (via `next`), ticking the active one and applying its output to the control.
// `resolve` maps a `next` name to the parsed KeyframeAnim (owned by the caller); return null to end
// the chain.
class UIAnimationComponent {
public:
    using Resolve = std::function<const KeyframeAnim*(const std::string& name)>;

    // Start playing `first` on `control` (captures the control's current alpha as the base).
    void play(const KeyframeAnim& first, const UIControl& control);

    // Advance the active animation by dt, apply to `control`, and advance to `next` on
    // completion. No-op when nothing is playing. Returns true while an animation is active.
    bool tick(UIControl& control, float dt, const Resolve& resolve);

    bool active() const { return mCur.has_value(); }
    const AnimOutput& lastOutput() const { return mLast; }

private:
    std::optional<RunningAnim> mCur;
    float mStartAlpha = 1.0f;
    AnimOutput mLast;
};

} // namespace brera
