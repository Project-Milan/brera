#include "brera/sequence_exec.hpp"

namespace brera {

SequenceExecutor::SequenceExecutor(std::vector<SeqEntry> timeline, ControlResolver control, AnimationResolver animation,
                                   SeqEventSink sink, TimelineResolver timelineAnim)
    : mPlayer(std::move(timeline)), mControl(std::move(control)), mAnimation(std::move(animation)),
      mTimelineAnim(std::move(timelineAnim)), mSink(std::move(sink)) {}

void SequenceExecutor::update(float dt) {
    // 1) Fire the entries that became due this tick.
    for (const SeqEntry* e : mPlayer.tick(dt)) {
        if (e->kind == SeqEntryKind::Command) {
            UIControl* target = mControl ? mControl(*e) : nullptr;
            std::optional<KeyframeAnim> anim = mAnimation ? mAnimation(*e) : std::nullopt;
            // A command maps to EITHER a keyframe tween (JSON `animations`) or a `.uianimation`
            // timeline asset (the MoLang-curve path). Try the keyframe resolver first, then the
            // timeline resolver; only if neither maps is the command counted unresolved.
            std::optional<TimelineAnim> tl;
            if (target && !anim && mTimelineAnim) tl = mTimelineAnim(*e);
            if (target && anim) {
                mAnimStore.push_back(std::move(*anim));
                Active a;
                a.control = target;
                a.comp.play(mAnimStore.back(), *target);
                mActive.push_back(std::move(a));
                ++mStarted;
            } else if (target && tl) {
                mTlStore.push_back(std::move(*tl));
                ActiveTimeline a;
                a.control = target;
                a.comp.play(mTlStore.back(), *target);
                mActiveTimelines.push_back(std::move(a));
                ++mStarted;
            } else {
                ++mUnresolved;
            }
            if (mSink) mSink(*e); // let the caller observe commands too (resolved or not)
        } else {
            // Sound / Haptic / Marker: no built-in handling yet — surface to the caller.
            if (mSink) mSink(*e);
        }
    }

    // 2) Tick every active animation onto its control; drop the ones that finished. A keyframe
    //    anim's `next` chains within the control's own anim defs, not the sequence, so there is
    //    no cross-sequence resolver here (the AnimationResolver could be extended to supply it).
    for (auto it = mActive.begin(); it != mActive.end();) {
        bool stillRunning = it->comp.tick(*it->control, dt, /*resolve next*/ nullptr);
        if (stillRunning) ++it;
        else it = mActive.erase(it);
    }

    // 3) Tick the timeline (.uianimation / MoLang-curve) animations the same way. These loop by
    //    default, so in practice they persist until the executor is torn down.
    for (auto it = mActiveTimelines.begin(); it != mActiveTimelines.end();) {
        bool stillRunning = it->comp.tick(*it->control, dt);
        if (stillRunning) ++it;
        else it = mActiveTimelines.erase(it);
    }
}

bool SequenceExecutor::done() const { return mPlayer.done() && mActive.empty() && mActiveTimelines.empty(); }

} // namespace brera
