#include "brera/sequence.hpp"

#include <algorithm>

namespace brera {

using nlohmann::json;

namespace {

const json* find(const json& o, const char* key) {
    if (!o.is_object()) return nullptr;
    auto it = o.find(key);
    return it == o.end() ? nullptr : &*it;
}

float getf(const json& o, const char* key, float def) {
    const json* v = find(o, key);
    return (v && v->is_number()) ? v->get<float>() : def;
}

int geti(const json& o, const char* key, int def) {
    const json* v = find(o, key);
    return (v && v->is_number()) ? v->get<int>() : def;
}

std::string gets(const json& o, const char* key) {
    const json* v = find(o, key);
    return (v && v->is_string()) ? v->get<std::string>() : std::string();
}

json getj(const json& o, const char* key) {
    const json* v = find(o, key);
    return v ? *v : json(nullptr);
}

SeqEntry makeSound(const json& snd, float time) {
    SeqEntry e;
    e.kind = SeqEntryKind::Sound;
    e.time = time;
    e.soundName = gets(snd, "name");
    e.volume = getf(snd, "volume", 1.0f);
    e.pitch = getf(snd, "pitch", 1.0f);
    e.soundParams = getj(snd, "parameters");
    e.soundAction = gets(snd, "action"); // "stop_sound" or empty
    return e;
}

// Flatten `node` starting at base time `cursor`; append entries to `out`; return the max end
// time produced (so a serial parent can advance its cursor past this child).
float flattenNode(const json& node, float cursor, std::vector<SeqEntry>& out, const SeqDurationFn& duration) {
    if (!node.is_object()) return cursor;
    // `blocking: false`: the node runs, but its serial parent doesn't wait for it.
    if (duration) {
        const json* b = find(node, "blocking");
        if (b && b->is_boolean() && !b->get<bool>()) {
            json copy = node;
            copy.erase("blocking");
            flattenNode(copy, cursor, out, duration);
            return cursor;
        }
    }

    // `offset` delays the node from the cursor; `time` is its length (start = cursor +
    // offset, end = start + time) — for a command, the span it plays instead of its state's duration.
    const float offset = getf(node, "offset", 0.0f);
    const float length = getf(node, "time", 0.0f);
    const float start = cursor + offset;

    // Serial group: children chain — each starts after the previous child's latest entry.
    if (const json* seq = find(node, "sequence"); seq && seq->is_array()) {
        float c = start, maxEnd = start;
        for (const json& child : *seq) {
            const size_t first = out.size();
            float end = flattenNode(child, c, out, duration);
            // Commands of this step live until the step ends (the innermost serial step wins).
            if (duration)
                for (size_t i = first; i < out.size(); ++i)
                    if (out[i].kind == SeqEntryKind::Command && out[i].holdUntil < 0.0f) out[i].holdUntil = end;
            c = std::max(c, end);
            maxEnd = std::max(maxEnd, end);
        }
        return maxEnd;
    }

    // Parallel group: every child starts at the same cursor.
    if (const json* par = find(node, "parallel"); par && par->is_array()) {
        float maxEnd = start;
        for (const json& child : *par) maxEnd = std::max(maxEnd, flattenNode(child, start, out, duration));
        return maxEnd;
    }

    // Leaf: an animation command (+ optional attached sound/haptic).
    if (node.contains("animation_name")) {
        SeqEntry e;
        e.kind = SeqEntryKind::Command;
        e.time = start;
        e.animationName = gets(node, "animation_name");
        e.state = gets(node, "state");
        e.endState = gets(node, "endState");
        e.control = gets(node, "control");
        e.controlLayers = getj(node, "control_layers");
        e.data = getj(node, "data");
        e.position = getj(node, "position");
        e.layer = geti(node, "layer", 0);
        e.speed = getf(node, "speed", 1.0f);
        e.scale = getf(node, "scale", 1.0f);
        e.loop = find(node, "loop") && find(node, "loop")->is_boolean() ? node["loop"].get<bool>() : false;
        e.endAt = gets(node, "end_at");
        e.animationScale = getf(node, "animation_scale", 1.0f);
        e.positionOffset = getj(node, "position_offset");
        e.length = length;
        if (const json* st = find(node, "stretch_time"); st && st->is_boolean()) e.stretchTime = st->get<bool>();
        // It plays for `time`, else its state's duration, scaled by its speed; a looping command doesn't
        // hold its serial parent.
        const float span = length != 0.0f ? length : (duration ? duration(e.animationName, e.state, e.endState) : 0.0f);
        float end = start + span / (e.speed > 0.0f ? e.speed : 1.0f);
        if (e.loop && duration) end = start;
        out.push_back(std::move(e));

        if (const json* snd = find(node, "sound"); snd && snd->is_object()) out.push_back(makeSound(*snd, start));
        if (const json* hap = find(node, "haptic"); hap && hap->is_object()) {
            SeqEntry h;
            h.kind = SeqEntryKind::Haptic;
            h.time = start;
            h.hapticType = geti(*hap, "type", 0);
            out.push_back(std::move(h));
        }
        return end;
    }

    // Event: `controller_event` goes to the screen controller (IncrementRubies, XPSequenceOver, with
    // the node's `data`); `trigger_event` fires a trigger on the screen's animation controllers
    // (RubyPanelEnter → the wallet's ruby_balance_controller).
    const json* ctrlEv = find(node, "controller_event");
    const json* trigEv = find(node, "trigger_event");
    if ((ctrlEv && ctrlEv->is_string()) || (trigEv && trigEv->is_string())) {
        SeqEntry ev;
        ev.kind = SeqEntryKind::Event;
        ev.time = start;
        ev.controllerEvent = ctrlEv && ctrlEv->is_string();
        ev.eventName = (ev.controllerEvent ? ctrlEv : trigEv)->get<std::string>();
        ev.data = getj(node, "data");
        out.push_back(std::move(ev));
        if (const json* snd = find(node, "sound"); snd && snd->is_object()) out.push_back(makeSound(*snd, start));
        return start + length;
    }

    // Marker: a named sync point (zero length).
    if (node.contains("name")) {
        SeqEntry m;
        m.kind = SeqEntryKind::Marker;
        m.time = start;
        m.markerName = gets(node, "name");
        out.push_back(std::move(m));
        // A marker may still carry a standalone sound (some scripts attach one).
        if (const json* snd = find(node, "sound"); snd && snd->is_object()) out.push_back(makeSound(*snd, start));
        return start + length;
    }

    // A bare node that only carries a sound (fire-and-forget).
    if (const json* snd = find(node, "sound"); snd && snd->is_object()) {
        out.push_back(makeSound(*snd, start));
        return start + length;
    }

    return start + length;
}

} // namespace

std::vector<SeqEntry> flattenSequence(const json& baked, const SeqDurationFn& duration) {
    std::vector<SeqEntry> out;
    if (baked.is_object()) flattenNode(baked, 0.0f, out, duration);
    // Stable sort by time so same-time entries keep their tree (emission) order.
    std::stable_sort(out.begin(), out.end(), [](const SeqEntry& a, const SeqEntry& b) { return a.time < b.time; });
    return out;
}

SequencePlayer::SequencePlayer(std::vector<SeqEntry> entries) : mEntries(std::move(entries)) {
    if (!mEntries.empty()) mDuration = mEntries.back().time; // mEntries is sorted by time
}

void SequencePlayer::reset() {
    mNext = 0;
    mClock = 0.0f;
}

std::vector<const SeqEntry*> SequencePlayer::tick(float dt) {
    mClock += dt * mSpeed;
    std::vector<const SeqEntry*> fired;
    while (mNext < mEntries.size() && mEntries[mNext].time <= mClock) {
        fired.push_back(&mEntries[mNext]);
        ++mNext;
    }
    return fired;
}

} // namespace brera
