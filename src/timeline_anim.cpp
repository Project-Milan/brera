#include "brera/timeline_anim.hpp"

#include <algorithm>
#include <cmath>

namespace brera {

duomo::Value TimelineQueryResolver::query(const std::string& name, const std::vector<duomo::Value>& /*args*/) {
    // The animation clock. Animation curves read their time through these queries; we
    // supply the single running time `t` (seconds since the anim started). `time`/`time_stamp`
    // are aliases seen in UI/particle expressions. Everything else → 0 (MoLang default).
    if (name == "anim_time" || name == "life_time" || name == "time" || name == "time_stamp")
        return duomo::Value(static_cast<double>(t));
    if (name == "all_animations_finished" || name == "any_animation_finished") return duomo::Value(0.0);
    return duomo::Value(0.0);
}

bool TimelineChannel::animate(int comp, const std::string& source) {
    if (comp < 0 || comp >= TC_Count) return false;
    expr[comp] = duomo::Program::compile(source);
    animated[comp] = expr[comp].ok() && !source.empty();
    return expr[comp].ok();
}

TimelineTransform sampleChannel(const TimelineChannel& ch, duomo::Context& ctx, TimelineQueryResolver& clock, float t) {
    clock.t = t;
    TimelineTransform out;
    const float w = ch.weight;
    for (int i = 0; i < TC_Count; ++i) {
        float result;
        if (ch.animated[i]) {
            const float v = static_cast<float>(ch.expr[i].number(ctx));
            // The game blends the evaluated value toward the component's
            // identity by weight w: scale components toward 1, everything else additively onto base.
            const bool scaleLike = (i == TC_ScaleX || i == TC_ScaleY);
            result = scaleLike ? (v * w - w + 1.0f)      // identity 1 at w=0
                               : (ch.base[i] + v * w);   // additive (identity = base) at w=0
        } else {
            result = ch.base[i]; // untouched components rest at base
        }
        switch (i) {
        case TC_TransX: out.translation[0] = result; break;
        case TC_TransY: out.translation[1] = result; break;
        case TC_TransZ: out.translation[2] = result; break;
        case TC_Rot: out.rotation = result; break;
        case TC_ScaleX: out.scale[0] = result; break;
        case TC_ScaleY: out.scale[1] = result; break;
        default: break;
        }
    }
    return out;
}

void TimelineComponent::play(const TimelineAnim& anim, const UIControl& control, bool loop) {
    mAnim = &anim;
    mLoop = loop;
    mFinished = false;
    mElapsed = 0.0f;
    mBaseOffX = control.layout.offset.x.unit == DimUnit::Pixels ? control.layout.offset.x.value : 0.0f;
    mBaseOffY = control.layout.offset.y.unit == DimUnit::Pixels ? control.layout.offset.y.value : 0.0f;
    mCtx.resolver = &mClock;
}

bool TimelineComponent::tick(UIControl& control, float dt) {
    if (!mAnim) return false;
    // Re-point the context at THIS object's clock every tick: the component is often moved into a
    // container after play() (e.g. SequenceExecutor), which would leave a resolver set in play()
    // dangling at the moved-from object's clock. Setting it here is move/copy-proof.
    mCtx.resolver = &mClock;
    mElapsed += dt;
    const float dur = std::max(mAnim->duration, 1.0e-6f);
    float t;
    if (mElapsed >= dur) {
        if (mLoop) {
            mElapsed = std::fmod(mElapsed, dur);
            t = mElapsed;
        } else {
            t = dur;          // hold the final frame
            mFinished = true;
        }
    } else {
        t = mElapsed;
    }

    if (!mAnim->channels.empty()) {
        mLast = sampleChannel(mAnim->channels.front(), mCtx, mClock, t);
        // Apply translation as a layout-offset override (getLayoutAxisOffsetOverride); a
        // re-solveLayout turns it into motion. Scale/rotation/z stay in mLast (no control xform).
        control.layout.offset.x = {mBaseOffX + mLast.translation[0], DimUnit::Pixels, 0.0f};
        control.layout.offset.y = {mBaseOffY + mLast.translation[1], DimUnit::Pixels, 0.0f};
    }

    if (mFinished) {
        mAnim = nullptr;
        return false;
    }
    return true;
}

void KeyframeAnimComponent::play(const UiAnimationAsset& asset, int channelIndex, const UIControl& control, bool loop) {
    mAsset = asset;
    mChannel = channelIndex;
    mLoop = loop;
    mFinished = false;
    mElapsed = 0.0f;
    mDuration = mAsset.duration > 1.0e-6f ? mAsset.duration : 1.0f;
    mActive = channelIndex >= 0 && channelIndex < static_cast<int>(mAsset.channels.size());
    mLayer = mActive ? mAsset.channels[channelIndex].name : std::string();
    mBaseOffX = control.layout.offset.x.unit == DimUnit::Pixels ? control.layout.offset.x.value : 0.0f;
    mBaseOffY = control.layout.offset.y.unit == DimUnit::Pixels ? control.layout.offset.y.value : 0.0f;
    mLast = UiAnimSample{};
}

bool KeyframeAnimComponent::tick(UIControl& control, float dt) {
    if (!mActive) return false;
    mElapsed += dt;
    float t;
    if (mElapsed >= mDuration) {
        if (mLoop) {
            mElapsed = std::fmod(mElapsed, mDuration);
            t = mElapsed;
        } else {
            t = mDuration; // hold the final frame
            mFinished = true;
        }
    } else {
        t = mElapsed;
    }

    mLast = mAsset.channels[mChannel].sample(t);
    // Apply translation (property 0) as a layout-offset override, exactly as TimelineComponent
    // and the engine do; a re-solveLayout turns it into motion.
    if (mLast.hasTranslation) {
        control.layout.offset.x = {mBaseOffX + mLast.translation[0], DimUnit::Pixels, 0.0f};
        control.layout.offset.y = {mBaseOffY + mLast.translation[1], DimUnit::Pixels, 0.0f};
    }

    if (mFinished) {
        mActive = false;
        return false;
    }
    return true;
}

} // namespace brera
