// UI animation sequence scheduler (connects the QuickJS bake to the keyframe tick).
//
// ui_anim_script evaluates a sequence `.js` once and returns a declarative tree of serial
// `{sequence:[…]}` / parallel `{parallel:[…]}` groups, leaf animation commands, and named
// sync markers. The engine does NOT walk that tree live: the game
// parses it into a flat, time-ordered list of entries
// which it then plays by firing entries as the
// clock passes their time. This file reproduces that compile + play.
//
// Timing model: a time cursor flows down the tree.
//   * a leaf's start time  = cursor + `offset`; its `time` is a length (end = start + time);
//   * a SERIAL `sequence`   advances the cursor to the max end-time of each child before the next
//     (so timing is driven by explicit `offset`s and markers, NOT by animation durations —
//     commands don't lengthen the serial cursor, markers/offsets do);
//   * a PARALLEL `parallel` starts every child at the same cursor;
//   * a MARKER `{name, offset}` is a zero-length entry other entries reference via `end_at`
//     (e.g. a looping command plays until its `end_at` marker's time);
//   * `sound` / `haptic` on a command become their own entries at the command's time.
// `speed` / `scale` are carried on the entry and handed to the started animation (they scale the
// animation, not the sequence clock).
#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace brera {

enum class SeqEntryKind { Command, Sound, Haptic, Marker, Event };

// One flattened timeline entry at an absolute `time` (seconds from the sequence start).
struct SeqEntry {
    float time = 0.0f;
    SeqEntryKind kind = SeqEntryKind::Command;

    // Command: start animation `animationName` state `state` on the target control.
    std::string animationName;
    std::string state;          // "Enter" / "Exit" / "Loop" / "Fly" / …
    std::string endState;       // optional second state (state transition)
    std::string control;        // target control name / path ("(Challenge Card)", …)
    nlohmann::json controlLayers;  // {layerName: assetName} mapping, or null
    nlohmann::json data;           // named inputs forwarded to the animation, or null
    nlohmann::json position;       // explicit screen position [x, y] (the VFX commands), or null
    int layer = 0;
    float speed = 1.0f;
    float scale = 1.0f;          // element sizes
    float animationScale = 1.0f; // the whole animation about its anchor: spread and sizes
    nlohmann::json positionOffset; // [x, y] added to the anchor (UI px), or null
    float length = 0.0f;         // `time`: how long it plays (0 = its state's duration)
    bool stretchTime = true;     // with `time`: the state is stretched to fill it (else plays at speed)
    bool loop = false;
    std::string endAt;          // marker name this entry runs until (loops/holds)
    // With a duration callback: when the serial step containing this command ends (the sequence moves
    // on) — a command without end_at lives until then, holding its final pose. -1 = no serial parent.
    float holdUntil = -1.0f;

    // Sound: a sound event ({name, volume, pitch, parameters} or action:"stop_sound").
    std::string soundName;
    float volume = 1.0f;
    float pitch = 1.0f;
    nlohmann::json soundParams; // array of {name,index,value}, or null
    std::string soundAction;    // "stop_sound" to stop instead of play, else empty

    // Haptic: a haptic pulse of `hapticType`.
    int hapticType = 0;

    // Marker: a named sync point (referenced by other entries' endAt).
    std::string markerName;

    // Event: a `controller_event` (to the screen controller, with `data`) or a `trigger_event` (to the
    // screen's animation controllers).
    std::string eventName;
    bool controllerEvent = false;
};

// How long a command plays before a serial sequence moves on: its animation state's duration / speed
// (UiAnimAssetLibrary::stateDuration). Return 0 for an unknown animation.
// `endState` (optional): the command plays from `state`'s start through the end of `endState`.
using SeqDurationFn =
    std::function<float(const std::string& animationName, const std::string& state, const std::string& endState)>;

// Compile a baked sequence tree (ui_anim_script output) into a time-ordered entry list.
// Entries are sorted by `time` (stable, so same-time order follows tree order).
//
// With `duration`, timing follows the engine's sequence semantics: a command in a serial `sequence`
// blocks for its state's duration / speed (an `end_at` only extends how long the element lives, not
// how long it blocks), and any node marked `blocking: false` doesn't hold its serial parent. Without
// it (the original behaviour) commands are zero-length.
std::vector<SeqEntry> flattenSequence(const nlohmann::json& baked, const SeqDurationFn& duration = {});

// Plays a flattened sequence against a clock: tick(dt) advances the clock and returns the
// entries that fire this tick (time-ordered); each fires exactly once. The caller executes the
// fired entries (start keyframe animations on controls, play sounds, fire haptics) — this only
// schedules. Markers fire like any entry so a loop executor can stop at its endAt.
class SequencePlayer {
public:
    SequencePlayer() = default;
    explicit SequencePlayer(std::vector<SeqEntry> entries);

    // Advance the clock by dt*speed and return pointers to the entries that became due this tick,
    // in time order. Pointers are stable for the player's lifetime.
    std::vector<const SeqEntry*> tick(float dt);

    bool done() const { return mNext >= mEntries.size(); }
    float clock() const { return mClock; }
    float duration() const { return mDuration; } // time of the last entry
    void setSpeed(float s) { mSpeed = s; }
    void reset();

    const std::vector<SeqEntry>& entries() const { return mEntries; }

private:
    std::vector<SeqEntry> mEntries; // sorted by time
    std::size_t mNext = 0;          // index of the next unfired entry
    float mClock = 0.0f;
    float mSpeed = 1.0f;
    float mDuration = 0.0f;
};

} // namespace brera
