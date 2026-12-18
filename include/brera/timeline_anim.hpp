// the MoLang-driven `.uianimation` transform runtime.
//
// This is the second animation path in Minecraft Earth's UI. The keyframe-tween path (animation.hpp) covers the
// JSON `animations` block; THIS covers the compiled `.uianimation` assets a UI *sequence* resolves
// by `animation_name`. An asset is a serialized timeline (uianimation_asset.hpp): per
// target layer (channel) a base transform plus, per animated transform component, a curve that is a
// **MoLang expression**, evaluated by duomo.
//
// As the format samples: every
// frame it evaluates each component's expression at the current
// animation time `t`, then blends the result toward the component's identity by a weight `w`:
//     additive components (translation, rotation):   out = base + v*w        (identity = base)
//     scale components (identity 1):                  out = v*w - w + 1
// The time `t` reaches the expression through the animation-clock queries (`query.anim_time` /
// `query.life_time`), supplied here by TimelineQueryResolver. This matches how Bedrock animation
// curves read time; JS is NEVER run per frame — a sequence `.js` is baked once, and the curves are
// these MoLang expressions sampled natively (the run-once-and-bake model).
//
// What is and isn't known: the per-component MoLang curves come from the channel header's
// expression — the trailing binary *keyframe track* vector is not decoded yet
// so a real asset's multi-keyframe curves can't be loaded
// in full. The sampler + blend math here are the engine's, and are driven either from the decoded
// channel expression or from authored channels (the viewer demo / tests), so the pipeline is real
// end to end and gives visible motion today; loading every real asset's full curve set lands when
// the keyframe-element reader is written. The slot semantics of the 6 base floats aren't fully
// known either, so authored channels set them explicitly.
#pragma once

#include <array>
#include <string>
#include <vector>

#include "brera/control.hpp"
#include "brera/uianimation_asset.hpp"
#include "duomo/duomo.hpp"

namespace brera {

// The 6 transform components a channel animates, in the engine's slot order:
// translation xyz, rotation, scale xy.
enum TimelineComp { TC_TransX = 0, TC_TransY, TC_TransZ, TC_Rot, TC_ScaleX, TC_ScaleY, TC_Count };

// A transform sampled from a channel at one instant. Identity = no translation, no rotation, unit
// scale — so a channel with no animated components leaves its control untouched.
struct TimelineTransform {
    float translation[3] = {0.0f, 0.0f, 0.0f};
    float rotation = 0.0f;              // degrees
    float scale[2] = {1.0f, 1.0f};
};

// Supplies the animation clock `t` (seconds since the anim started) to the MoLang curve
// expressions, through the standard Bedrock animation-time queries. The sampler sets `t` each
// frame; unknown queries return 0 (faithful MoLang default). This is the `renderParams` seam.
class TimelineQueryResolver : public duomo::IQueryResolver {
public:
    float t = 0.0f;
    duomo::Value query(const std::string& name, const std::vector<duomo::Value>& args) override;
};

// One channel of a timeline — a named target layer, a base transform, and up to 6
// per-component MoLang curves compiled once. `animated[i]` is the channel's component mask.
struct TimelineChannel {
    std::string layer;                                 // target control-layer name ("Origin", …)
    float base[TC_Count] = {0, 0, 0, 0, 1, 1};         // base transform (unit scale on 4/5)
    std::array<duomo::Program, TC_Count> expr;        // curve per component ("" / unset = none)
    std::array<bool, TC_Count> animated{};             // which components have a curve (mask bits)
    float weight = 1.0f;                               // blend weight w (animate())

    // Compile `source` as the curve for component `comp`; marks it animated iff it compiled and is
    // non-empty. Returns whether it compiled (an empty source compiles to the constant 0).
    bool animate(int comp, const std::string& source);
};

// A parsed/authored `.uianimation`: channels + a nominal duration (seconds). The whole asset is
// sampled per frame; there is no per-frame JS.
struct TimelineAnim {
    float duration = 1.0f;
    std::vector<TimelineChannel> channels;
};

// Evaluate one channel at time `t`. Each animated
// component's expression is evaluated at `t`, then blended toward its identity by weight `w`
// (additive for translation/rotation, multiplicative-to-1 for scale); non-animated components stay
// at base. `clock` is `ctx`'s resolver — passed so the sampler can set the time.
TimelineTransform sampleChannel(const TimelineChannel& ch, duomo::Context& ctx, TimelineQueryResolver& clock, float t);

// Per-control timeline player. Plays a
// TimelineAnim on a target control: advances the clock, samples channel 0, and applies the
// translation as a layout-offset override so a
// re-solveLayout turns it into motion. Scale/rotation/z are sampled and exposed via
// lastTransform() but not yet applied (the renderer has no per-control transform — the same
// deferral ui_animation makes for uv/flip_book).
class TimelineComponent {
public:
    // Start `anim` on `control` (captures the control's current pixel offset as the base). `loop`
    // wraps the clock at `duration`; otherwise it holds the final frame and finishes.
    void play(const TimelineAnim& anim, const UIControl& control, bool loop = true);

    // Advance by dt, sample channel 0, write the offset override. Returns true while running.
    bool tick(UIControl& control, float dt);

    bool active() const { return mAnim != nullptr; }
    const TimelineTransform& lastTransform() const { return mLast; }
    float elapsed() const { return mElapsed; }

private:
    const TimelineAnim* mAnim = nullptr;
    bool mLoop = true;
    bool mFinished = false;
    float mElapsed = 0.0f;
    float mBaseOffX = 0.0f, mBaseOffY = 0.0f; // control's layout offset when play() began
    duomo::Context mCtx;
    TimelineQueryResolver mClock;
    TimelineTransform mLast;
};

// Plays a parsed `.uianimation` channel's REAL keyframe curves on a control — the keyframe half of
// the runtime (TimelineComponent above plays the MoLang-expression half). Each frame it samples the
// channel's translation (property 0) at the clock time via the native
// keyframe sampler (linear / cubic-bezier) and writes it as a layout-offset override
// — the same apply path TimelineComponent uses.
// Scale (property 1) is sampled and exposed via
// lastSample() but not applied (no per-control scale/rotation transform in the renderer yet).
class KeyframeAnimComponent {
public:
    // Start `asset` channel `channelIndex` on `control`. The asset is copied, so the caller needn't
    // keep it alive. `loop` wraps the clock at the asset duration; otherwise it holds the last frame.
    void play(const UiAnimationAsset& asset, int channelIndex, const UIControl& control, bool loop = true);
    bool tick(UIControl& control, float dt);
    bool active() const { return mActive; }
    const UiAnimSample& lastSample() const { return mLast; }
    float elapsed() const { return mElapsed; }
    float duration() const { return mDuration; }
    const std::string& layer() const { return mLayer; }

private:
    UiAnimationAsset mAsset;
    int mChannel = -1;
    bool mActive = false, mLoop = true, mFinished = false;
    float mElapsed = 0.0f, mDuration = 1.0f;
    float mBaseOffX = 0.0f, mBaseOffY = 0.0f;
    std::string mLayer;
    UiAnimSample mLast;
};

} // namespace brera
