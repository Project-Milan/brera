// UI animation sequence executor (ties the scheduler to the keyframe tick).
//
// The last piece of the pipeline. ui_anim_script bakes a sequence `.js` into a tree;
// ui_sequence::flattenSequence compiles that tree into a time-ordered SeqEntry timeline;
// SequencePlayer fires entries as the clock passes their time. This executor consumes the
// fired entries: for each Command it resolves the target control (`control`/`control_layers`)
// and the animation (`animation_name` + `state`), starts a keyframe animation on that control
// via its animation component, and ticks the active animations each frame — the orchestration
// an animation controller and sequence system do (controls hold an animation component;
// sequence entries start/trigger animations on target
// controls; the controller ticks them; `end_at` markers are screen events). Sound/haptic/marker
// entries are surfaced to a sink (audio/haptics aren't implemented yet).
//
// The two resolvers are the integration seams with the screen/document: how an `animation_name`
// + `state` becomes a concrete keyframe animation, and how a `control` reference becomes a live
// UIControl, are screen-specific and supplied by the caller. A command the resolvers can't map
// (e.g. a VFX-component spawn not yet modelled) is counted as unresolved and skipped — faithful
// graceful degradation, so a partially-supported screen still plays what it can.
#pragma once

#include <deque>
#include <functional>
#include <optional>
#include <vector>

#include "brera/animation.hpp"
#include "brera/control.hpp"
#include "brera/sequence.hpp"
#include "brera/timeline_anim.hpp"

namespace brera {

// Resolve a fired command's target control (by its `control` reference). Null => skip.
using ControlResolver = std::function<UIControl*(const SeqEntry&)>;

// Resolve a fired command to the keyframe animation to play on the target control. nullopt =>
// the command isn't a keyframe animation we model yet (skip, count as unresolved).
using AnimationResolver = std::function<std::optional<KeyframeAnim>(const SeqEntry&)>;

// Resolve a fired command to a `.uianimation` TimelineAnim (the MoLang-curve path) to play on the
// target control. Tried when the keyframe AnimationResolver returns nullopt — so a command maps to
// either a keyframe tween OR a timeline asset. nullopt => not a timeline either.
using TimelineResolver = std::function<std::optional<TimelineAnim>(const SeqEntry&)>;

// Receives Sound/Haptic/Marker entries as they fire (and Commands that resolved, if desired).
using SeqEventSink = std::function<void(const SeqEntry&)>;

class SequenceExecutor {
public:
    SequenceExecutor(std::vector<SeqEntry> timeline, ControlResolver control, AnimationResolver animation,
                     SeqEventSink sink = {}, TimelineResolver timelineAnim = {});

    // Advance the whole pipeline by dt: fire due entries (start keyframe anims on resolved
    // controls, surface sound/haptic/marker to the sink), then tick every active animation onto
    // its control. Finished animations are dropped.
    void update(float dt);

    // True once the timeline is exhausted and no animation is still running.
    bool done() const;

    int activeCount() const { return static_cast<int>(mActive.size() + mActiveTimelines.size()); }
    int startedCommands() const { return mStarted; }   // commands that resolved + started
    int unresolvedCommands() const { return mUnresolved; } // commands skipped (no resolve)
    const SequencePlayer& player() const { return mPlayer; }

    void setSpeed(float s) { mPlayer.setSpeed(s); }

private:
    struct Active {
        UIControl* control = nullptr;
        UIAnimationComponent comp;
    };

    struct ActiveTimeline {
        UIControl* control = nullptr;
        TimelineComponent comp;
    };

    SequencePlayer mPlayer;
    ControlResolver mControl;
    AnimationResolver mAnimation;
    TimelineResolver mTimelineAnim;
    SeqEventSink mSink;

    // Owns the resolved animations for the lifetime their components reference them (deques so a
    // component's internal pointer into the store stays valid as more are appended).
    std::deque<KeyframeAnim> mAnimStore;
    std::deque<TimelineAnim> mTlStore;
    std::vector<Active> mActive;
    std::vector<ActiveTimeline> mActiveTimelines;
    int mStarted = 0;
    int mUnresolved = 0;
};

} // namespace brera
