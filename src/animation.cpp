#include "brera/animation.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

#include "brera/factory.hpp"

namespace brera {

using nlohmann::json;

namespace {

constexpr float kPi = std::numbers::pi_v<float>;
// Duration is clamped to a small epsilon before dividing, so a zero-duration anim resolves
// instantly to its end value.
constexpr float kDurEps = 1.0e-6f;

const json* find(const json& props, const char* key) {
    if (!props.is_object()) return nullptr;
    auto it = props.find(key);
    return it == props.end() ? nullptr : &*it;
}

float numProp(const json& props, const char* key, float def) {
    const json* v = find(props, key);
    return (v && v->is_number()) ? v->get<float>() : def;
}

int intProp(const json& props, const char* key, int def) {
    const json* v = find(props, key);
    return (v && v->is_number()) ? v->get<int>() : def;
}

bool boolProp(const json& props, const char* key, bool def) {
    const json* v = find(props, key);
    return (v && v->is_boolean()) ? v->get<bool>() : def;
}

std::string strProp(const json& props, const char* key) {
    const json* v = find(props, key);
    return (v && v->is_string()) ? v->get<std::string>() : std::string();
}

Vec2 vec2Prop(const json& props, const char* key, Vec2 def) {
    const json* v = find(props, key);
    if (v && v->is_array() && v->size() >= 2 && (*v)[0].is_number() && (*v)[1].is_number())
        return Vec2{(*v)[0].get<float>(), (*v)[1].get<float>()};
    return def;
}

// [x, y] of layout dimensions; a bare pixel 0 where missing or unreadable.
LayoutVec2 dimsProp(const json& props, const char* key) {
    LayoutVec2 out{{0, DimUnit::Pixels}, {0, DimUnit::Pixels}};
    const json* v = find(props, key);
    if (!v || !v->is_array() || v->size() < 2) return out;
    out.x = parseLayoutDim((*v)[0]);
    out.y = parseLayoutDim((*v)[1]);
    return out;
}

// [r, g, b] or [r, g, b, a]; white where missing.
Vec4 colorProp(const json& props, const char* key) {
    const json* v = find(props, key);
    if (!v || !v->is_array() || v->size() < 3) return {1, 1, 1, 1};
    auto at = [&](size_t i, float d) { return i < v->size() && (*v)[i].is_number() ? (*v)[i].get<float>() : d; };
    return {at(0, 1.0f), at(1, 1.0f), at(2, 1.0f), at(3, 1.0f)};
}

AnimType parseAnimType(const std::string& s) {
    if (s == "alpha") return AnimType::Alpha;
    if (s == "clip") return AnimType::Clip;
    if (s == "color") return AnimType::Color;
    if (s == "flip_book") return AnimType::FlipBook;
    if (s == "offset") return AnimType::Offset;
    if (s == "size") return AnimType::Size;
    if (s == "uv") return AnimType::Uv;
    if (s == "wait") return AnimType::Wait;
    if (s == "aseprite_flip_book") return AnimType::AsepriteFlipBook;
    return AnimType::Unknown;
}

float outBounce(float t) {
    constexpr float n1 = 7.5625f, d1 = 2.75f;
    if (t < 1.0f / d1) return n1 * t * t;
    if (t < 2.0f / d1) {
        t -= 1.5f / d1;
        return n1 * t * t + 0.75f;
    }
    if (t < 2.5f / d1) {
        t -= 2.25f / d1;
        return n1 * t * t + 0.9375f;
    }
    t -= 2.625f / d1;
    return n1 * t * t + 0.984375f;
}

} // namespace

Easing parseEasing(const std::string& n) {
    static const std::pair<const char*, Easing> kNames[] = {
        {"linear", Easing::Linear},           {"spring", Easing::Spring},
        {"in_sine", Easing::InSine},          {"out_sine", Easing::OutSine},
        {"in_out_sine", Easing::InOutSine},   {"in_quad", Easing::InQuad},
        {"out_quad", Easing::OutQuad},        {"in_out_quad", Easing::InOutQuad},
        {"in_cubic", Easing::InCubic},        {"out_cubic", Easing::OutCubic},
        {"in_out_cubic", Easing::InOutCubic}, {"in_quart", Easing::InQuart},
        {"out_quart", Easing::OutQuart},      {"in_out_quart", Easing::InOutQuart},
        {"in_quint", Easing::InQuint},        {"out_quint", Easing::OutQuint},
        {"in_out_quint", Easing::InOutQuint}, {"in_expo", Easing::InExpo},
        {"out_expo", Easing::OutExpo},        {"in_out_expo", Easing::InOutExpo},
        {"in_circ", Easing::InCirc},          {"out_circ", Easing::OutCirc},
        {"in_out_circ", Easing::InOutCirc},   {"in_bounce", Easing::InBounce},
        {"out_bounce", Easing::OutBounce},    {"in_out_bounce", Easing::InOutBounce},
        {"in_back", Easing::InBack},          {"out_back", Easing::OutBack},
        {"in_out_back", Easing::InOutBack},   {"in_elastic", Easing::InElastic},
        {"out_elastic", Easing::OutElastic},  {"in_out_elastic", Easing::InOutElastic},
    };
    for (const auto& [name, e] : kNames)
        if (n == name) return e;
    return Easing::Linear;
}

float easeFraction(Easing e, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    const float c1 = 1.70158f;       // "back" overshoot
    const float c3 = c1 + 1.0f;
    switch (e) {
    case Easing::Linear: return t;

    case Easing::InSine: return 1.0f - std::cos((t * kPi) / 2.0f);
    case Easing::OutSine: return std::sin((t * kPi) / 2.0f);
    case Easing::InOutSine: return -(std::cos(kPi * t) - 1.0f) / 2.0f;

    case Easing::InQuad: return t * t;
    case Easing::OutQuad: return 1.0f - (1.0f - t) * (1.0f - t);
    case Easing::InOutQuad: return t < 0.5f ? 2.0f * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 2.0f) / 2.0f;

    case Easing::InCubic: return t * t * t;
    case Easing::OutCubic: return 1.0f - std::pow(1.0f - t, 3.0f);
    case Easing::InOutCubic: return t < 0.5f ? 4.0f * t * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 3.0f) / 2.0f;

    case Easing::InQuart: return t * t * t * t;
    case Easing::OutQuart: return 1.0f - std::pow(1.0f - t, 4.0f);
    case Easing::InOutQuart: return t < 0.5f ? 8.0f * t * t * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 4.0f) / 2.0f;

    case Easing::InQuint: return t * t * t * t * t;
    case Easing::OutQuint: return 1.0f - std::pow(1.0f - t, 5.0f);
    case Easing::InOutQuint:
        return t < 0.5f ? 16.0f * t * t * t * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 5.0f) / 2.0f;

    case Easing::InExpo: return t <= 0.0f ? 0.0f : std::pow(2.0f, 10.0f * t - 10.0f);
    case Easing::OutExpo: return t >= 1.0f ? 1.0f : 1.0f - std::pow(2.0f, -10.0f * t);
    case Easing::InOutExpo:
        if (t <= 0.0f) return 0.0f;
        if (t >= 1.0f) return 1.0f;
        return t < 0.5f ? std::pow(2.0f, 20.0f * t - 10.0f) / 2.0f : (2.0f - std::pow(2.0f, -20.0f * t + 10.0f)) / 2.0f;

    case Easing::InCirc: return 1.0f - std::sqrt(1.0f - t * t);
    case Easing::OutCirc: return std::sqrt(1.0f - (t - 1.0f) * (t - 1.0f));
    case Easing::InOutCirc: {
        const float u = 2.0f * t;
        return u < 1.0f ? -0.5f * (std::sqrt(1.0f - u * u) - 1.0f)
                        : 0.5f * (std::sqrt(1.0f - (u - 2.0f) * (u - 2.0f)) + 1.0f);
    }

    case Easing::InBounce: return 1.0f - outBounce(1.0f - t);
    case Easing::OutBounce: return outBounce(t);
    case Easing::InOutBounce:
        return t < 0.5f ? (1.0f - outBounce(1.0f - 2.0f * t)) / 2.0f : (1.0f + outBounce(2.0f * t - 1.0f)) / 2.0f;

    case Easing::InBack: return c3 * t * t * t - c1 * t * t;
    case Easing::OutBack: return 1.0f + c3 * std::pow(t - 1.0f, 3.0f) + c1 * std::pow(t - 1.0f, 2.0f);
    case Easing::InOutBack: {
        const float c2 = c1 * 1.525f;
        return t < 0.5f ? (std::pow(2.0f * t, 2.0f) * ((c2 + 1.0f) * 2.0f * t - c2)) / 2.0f
                        : (std::pow(2.0f * t - 2.0f, 2.0f) * ((c2 + 1.0f) * (t * 2.0f - 2.0f) + c2) + 2.0f) / 2.0f;
    }

    // Elastic: a decaying sine of period 0.3. in_out keeps the in curve's phase, on twice the rate
    // (sin π(40t/3 − 43/6)), so the halves meet at 0.5.
    case Easing::InElastic:
        if (t <= 0.0f || t >= 1.0f) return t;
        return -std::exp2(10.0f * t - 10.0f) * std::sin(kPi * (20.0f / 3.0f * t - 43.0f / 6.0f));
    case Easing::OutElastic:
        if (t <= 0.0f || t >= 1.0f) return t;
        return std::exp2(-10.0f * t) * std::sin(kPi * (20.0f / 3.0f * t - 0.5f)) + 1.0f;
    case Easing::InOutElastic: {
        if (t <= 0.0f || t >= 1.0f) return t;
        const float u = 2.0f * t;
        const float s = std::sin(kPi * (40.0f / 3.0f * t - 43.0f / 6.0f));
        return u < 1.0f ? -0.5f * std::exp2(10.0f * (u - 1.0f)) * s : 1.0f + 0.5f * std::exp2(-10.0f * (u - 1.0f)) * s;
    }

    // A damped overshoot settling to 1. f(0)=0, f(1)=1.
    case Easing::Spring:
        return (std::sin(t * kPi * (0.2f + 2.5f * t * t * t)) * std::pow(1.0f - t, 2.2f) + t) *
               (1.0f + 1.2f * (1.0f - t));
    }
    return t;
}

float easeLerp(Easing e, float from, float to, float t) { return from + (to - from) * easeFraction(e, t); }

LayoutDim lerpLayoutDim(const LayoutDim& from, const LayoutDim& to, float t) {
    auto lerp = [t](float a, float b) { return a + (b - a) * t; };
    auto mixable = [](DimUnit u) { return u != DimUnit::Fill && u != DimUnit::Default; };
    if (!mixable(from.unit) || !mixable(to.unit)) return t >= 1.0f ? to : from;
    if (from.unit == to.unit) return {lerp(from.value, to.value), from.unit, lerp(from.addPixels, to.addPixels)};
    // A pixel side is 0 of the other's unit plus its pixels.
    if (from.unit == DimUnit::Pixels)
        return {lerp(0.0f, to.value), to.unit, lerp(from.value + from.addPixels, to.addPixels)};
    if (to.unit == DimUnit::Pixels)
        return {lerp(from.value, 0.0f), from.unit, lerp(from.addPixels, to.value + to.addPixels)};
    return t >= 1.0f ? to : from;
}

KeyframeAnim parseKeyframeAnim(const UIResolvedDef& def) { return parseKeyframeAnim(def.props); }

std::shared_ptr<const ParsedAnimLink> parseAnimLink(const json& p) {
    auto link = std::make_shared<ParsedAnimLink>();
    link->def = parseKeyframeAnim(p);
    link->playEvent = strProp(p, "play_event");
    link->resetEvent = strProp(p, "reset_event");
    link->endEvent = strProp(p, "end_event");
    return link;
}

KeyframeAnim parseKeyframeAnim(const json& p) {
    KeyframeAnim a;
    a.type = parseAnimType(strProp(p, "anim_type"));
    a.duration = numProp(p, "duration", 0.0f);
    a.easing = parseEasing(strProp(p, "easing"));
    a.next = strProp(p, "next");
    a.destroyAtEnd = strProp(p, "destroy_at_end");
    a.waitUntilRendered = boolProp(p, "wait_until_rendered_to_play", false);

    switch (a.type) {
    case AnimType::Alpha:
        a.fromAlpha = numProp(p, "from", 1.0f);
        a.toAlpha = numProp(p, "to", 1.0f);
        a.scaleFromStartingAlpha = boolProp(p, "scale_from_starting_alpha", false);
        break;
    case AnimType::Offset:
    case AnimType::Size:
        a.fromDim = dimsProp(p, "from");
        a.toDim = dimsProp(p, "to");
        break;
    case AnimType::Uv:
        a.fromUv = vec2Prop(p, "from", Vec2{0, 0});
        a.toUv = vec2Prop(p, "to", Vec2{0, 0});
        break;
    case AnimType::Color:
        a.fromColor = colorProp(p, "from");
        a.toColor = colorProp(p, "to");
        break;
    case AnimType::Clip:
        a.fromClip = numProp(p, "from", 0.0f);
        a.toClip = numProp(p, "to", 0.0f);
        break;
    case AnimType::FlipBook:
        a.fps = numProp(p, "fps", 0.0f);
        a.frameCount = intProp(p, "frame_count", 1);
        a.reversible = boolProp(p, "reversible", false);
        a.looping = boolProp(p, "looping", true);
        break;
    case AnimType::Wait:
    case AnimType::AsepriteFlipBook:
    case AnimType::Unknown: break;
    }
    return a;
}

int stepFlipBook(const KeyframeAnim& a, PropertyAnim::FlipBook& s, float dt) {
    s.frameTime += dt;
    const float frameLength = 1.0f / a.fps; // (fps 0: never steps)
    if (!s.finished && s.frameTime >= frameLength) {
        s.frameTime -= frameLength;
        if (s.frame + 1 >= a.frameCount && !a.looping) s.finished = true; // stays on its last frame
        else if (++s.frame >= a.frameCount) { // a pass done: start over, the other way round when reversible
            s.frame = 0;
            if (a.reversible) s.backwards = !s.backwards;
        }
    }
    return s.backwards ? a.frameCount - 1 - s.frame : s.frame;
}

Vec2 flipBookUv(int frame, const SpriteComponent& sprite, const TexSizeFn& texSize) {
    float tw = 0, th = 0;
    if (!texSize || !texSize(sprite.texture, tw, th)) return {0, 0};
    const int texW = static_cast<int>(tw), texH = static_cast<int>(th);
    const Vec2 cell = sprite.uvSize.value_or(Vec2{tw, th});
    const int cellW = static_cast<int>(cell.x), cellH = static_cast<int>(cell.y);
    const int cols = cellW ? texW / cellW : 0, rows = cellH ? texH / cellH : 0;
    if (texW <= 0 || texH <= 0 || cols <= 0 || rows <= 0) return {0, 0};
    const int row = frame / cols;
    return {static_cast<float>((frame - row * cols) * cellW), static_cast<float>(row * cellH)};
}

AnimOutput RunningAnim::tick(float startAlpha, float dt) {
    mElapsed += dt;
    const float dur = std::max(mDef->duration, kDurEps);
    const float t = std::clamp(mElapsed / dur, 0.0f, 1.0f);

    AnimOutput out;
    out.running = t < 1.0f;
    mFinished = !out.running;

    const Easing e = mDef->easing;
    switch (mDef->type) {
    case AnimType::Alpha: {
        const float scale = mDef->scaleFromStartingAlpha ? startAlpha : 1.0f;
        out.hasAlpha = true;
        out.alpha = scale * easeLerp(e, mDef->fromAlpha, mDef->toAlpha, t);
        break;
    }
    case AnimType::Offset:
    case AnimType::Size: {
        const float f = easeFraction(e, t);
        const LayoutVec2 v{lerpLayoutDim(mDef->fromDim.x, mDef->toDim.x, f),
                           lerpLayoutDim(mDef->fromDim.y, mDef->toDim.y, f)};
        if (mDef->type == AnimType::Offset) {
            out.hasOffset = true;
            out.offset = v;
        } else {
            out.hasSize = true;
            out.size = v;
        }
        break;
    }
    case AnimType::Uv:
        out.hasUv = true;
        out.uv = {easeLerp(e, mDef->fromUv.x, mDef->toUv.x, t), easeLerp(e, mDef->fromUv.y, mDef->toUv.y, t)};
        break;
    case AnimType::Color:
        out.hasColor = true;
        out.color = {
            easeLerp(e, mDef->fromColor.x, mDef->toColor.x, t), easeLerp(e, mDef->fromColor.y, mDef->toColor.y, t),
            easeLerp(e, mDef->fromColor.z, mDef->toColor.z, t), easeLerp(e, mDef->fromColor.w, mDef->toColor.w, t)};
        break;
    case AnimType::Clip:
        out.hasClip = true;
        out.clip = easeLerp(e, mDef->fromClip, mDef->toClip, t);
        break;
    case AnimType::FlipBook:
    case AnimType::AsepriteFlipBook:
    case AnimType::Wait:
    case AnimType::Unknown: break;
    }
    return out;
}

namespace {

// Write a tick's output into the control: what `property` animates, or all of it (an `anims` entry).
void applyOutput(UIControl& c, const AnimOutput& out, AnimatedProperty property) {
    const bool any = property == AnimatedProperty::Any;
    if ((any || property == AnimatedProperty::Offset) && out.hasOffset) c.layout.offset = out.offset;
    if ((any || property == AnimatedProperty::Size) && out.hasSize) c.layout.size = out.size;
    if ((any || property == AnimatedProperty::Alpha) && out.hasAlpha) c.common.alpha = out.alpha;
    if (!c.sprite) return; // uv / color / clip are the image's
    if ((any || property == AnimatedProperty::Uv) && out.hasUv) c.sprite->uv = out.uv;
    if ((any || property == AnimatedProperty::Color) && out.hasColor) c.sprite->color = out.color;
    if ((any || property == AnimatedProperty::ClipRatio) && out.hasClip) c.sprite->clipRatio = out.clip;
}

// One tick over a tree: how a playing link's def is found, the events heard, where end events go, and
// whether `anims` lists play (the scoped tick only).
struct AnimTickPass {
    std::function<const json*(PropertyAnim&, const UIControl&, const PropertyBag*)> body;
    const std::vector<std::string>& events;
    std::vector<std::string>* fired;
    bool animsLists = false;
    float dt = 0.0f;
    const TexSizeFn& texSize;
};

// `path`: the control's ancestors, root first; `item`: the nearest factory entry's data; `parentShown`:
// every ancestor visible.
void tickControl(UIControl& c, const AnimTickPass& p, std::vector<UIControl*>& path, const PropertyBag* item,
                 bool parentShown) {
    if (c.collectionIndex >= 0) item = &c.collectionItem;
    auto heard = [&](const std::string& e) {
        return !e.empty() && std::find(p.events.begin(), p.events.end(), e) != p.events.end();
    };
    path.push_back(&c);
    // The control's animation_reset_name: each resettable animation goes back to its chain's first link
    // and that link's start value, waiting for its play event again (or playing at once without one).
    // All of them are reset before any plays (the reset event is handled before the play event).
    // (Without an event nothing can be heard: the name isn't looked up.)
    const bool resetAll = !p.events.empty() && heard(strProp(c.props, "animation_reset_name"));
    for (PropertyAnim& pa : c.propertyAnims) {
        if (pa.property == AnimatedProperty::Any && !p.animsLists) continue;
        if (!pa.firstKept) {
            pa.firstAnim = pa.anim;
            pa.firstInline = pa.inlineDef;
            pa.firstKept = true;
            pa.startAlpha = c.common.alpha;
        }
        if (resetAll) {
            PropertyAnim first = pa;
            first.anim = pa.firstAnim;
            first.inlineDef = pa.firstInline;
            first.scopedDef = nullptr;
            first.parsed.reset();
            const json* fb = first.inlineDef.is_object() ? &first.inlineDef : p.body(first, c, item);
            if (fb && fb->is_object() && boolProp(*fb, "resettable", true)) {
                const KeyframeAnim def = parseKeyframeAnim(*fb);
                if (def.type != AnimType::FlipBook) {
                    RunningAnim run(def);
                    applyOutput(c, run.tick(pa.startAlpha, 0.0f), pa.property);
                }
                pa = std::move(first);
                pa.elapsed = 0.0f;
                pa.done = false;
                pa.started = false;
                pa.flipBook.reset();
            }
        }
    }
    // shown: the control and all its ancestors visible (what wait_until_rendered_to_play waits for)
    const bool shown = parentShown && c.common.visible;
    for (PropertyAnim& pa : c.propertyAnims) {
        const bool any = pa.property == AnimatedProperty::Any;
        if (any && !p.animsLists) continue;
        // (an ended chain keeps its last link, which its reset event plays again)
        if (pa.done && p.events.empty()) continue;
        const json* body = pa.inlineDef.is_object() ? &pa.inlineDef : p.body(pa, c, item);
        if (!body || !body->is_object()) {
            pa.done = true;
            continue;
        }
        if (!pa.parsed) pa.parsed = parseAnimLink(*body);
        const std::shared_ptr<const ParsedAnimLink> link = pa.parsed; // (kept: the chain may move on below)
        const KeyframeAnim& def = link->def;
        const std::string& playEvent = link->playEvent;
        if (heard(link->resetEvent)) { // back to the start, and waiting again
            pa.done = false;
            pa.elapsed = 0.0f;
            pa.flipBook.reset();
            pa.started = playEvent.empty();
            if (!pa.started) { // the start's value, held until the play event
                RunningAnim run(def);
                applyOutput(c, run.tick(pa.startAlpha, 0.0f), pa.property);
            }
        }
        if (pa.done) continue;
        if (!pa.started) {
            if (!playEvent.empty() && !heard(playEvent)) continue; // waits, keeping the control's value
            if (def.waitUntilRendered && !shown) continue;        // …or until its control is first shown
            pa.started = true;
            pa.elapsed = 0.0f;
        }
        bool ended = false;
        if (def.type == AnimType::FlipBook) { // cycles for as long as the control lives, unless not looping
            if (!c.sprite || (!any && pa.property != AnimatedProperty::Uv)) continue;
            if (!pa.flipBook)
                pa.flipBook = PropertyAnim::FlipBook{}; // (not emplace(): libstdc++ sees the nested type as not
                                                        // default-constructible)
            c.sprite->uv = flipBookUv(stepFlipBook(def, *pa.flipBook, p.dt), *c.sprite, p.texSize);
            ended = pa.flipBook->finished;
        } else {
            RunningAnim run(def);
            const AnimOutput out = run.tick(pa.startAlpha, pa.elapsed + p.dt);
            pa.elapsed += p.dt;
            applyOutput(c, out, pa.property);
            ended = !out.running;
        }
        if (ended) { // the next link starts from 0 on the following frame
            if (p.fired && !link->endEvent.empty()) p.fired->push_back(link->endEvent);
            // destroy_at_end removes the nearest control so named, this one or an ancestor, and the chain
            // stops there; with none so named it carries on.
            bool destroyed = false;
            if (!def.destroyAtEnd.empty())
                for (auto it = path.rbegin(); it != path.rend() && !destroyed; ++it)
                    if ((*it)->name == def.destroyAtEnd) destroyed = (*it)->destroyPending = true;
            pa.started = false; // the next link waits for its own play event, if it has one
            std::string next = def.next;
            if (!next.empty() && next[0] == '@') next.erase(0, 1);
            // a `next` without a namespace is in its animation's
            if (const size_t dot = pa.anim.find('.');
                !next.empty() && next.find('.') == std::string::npos && dot != std::string::npos)
                next = pa.anim.substr(0, dot + 1) + next;
            pa.elapsed = 0.0f;
            pa.flipBook.reset();
            pa.done = next.empty() || destroyed;
            if (pa.done) continue; // the last value (or frame) stays
            pa.anim = next;
            pa.inlineDef = nullptr;
            pa.scopedDef = nullptr;
            pa.parsed.reset();
        }
    }
    for (UIControl& ch : c.children) tickControl(ch, p, path, item, shown);
    path.pop_back();
    // The children an animation destroyed leave the tree; a keyed factory remembers their keys.
    if (std::any_of(c.children.begin(), c.children.end(), [](const UIControl& ch) { return ch.destroyPending; })) {
        for (const UIControl& ch : c.children)
            if (ch.destroyPending && ch.factoryKey >= 0) c.destroyedKeys.push_back(ch.factoryKey);
        std::erase_if(c.children, [](const UIControl& ch) { return ch.destroyPending; });
    }
}

bool playing(const UIControl& c, bool shown) {
    shown = shown && c.common.visible;
    for (const PropertyAnim& a : c.propertyAnims)
        if (a.started && !a.done && (shown || !a.flipBook)) return true;
    for (const UIControl& ch : c.children)
        if (playing(ch, shown)) return true;
    return false;
}

} // namespace

void tickPropertyAnims(UIControl& c, const std::function<const json*(const std::string&)>& findAnim, float dt,
                       const std::vector<std::string>& events, std::vector<std::string>* fired,
                       const TexSizeFn& texSize) {
    const AnimTickPass pass{[&](PropertyAnim& pa, const UIControl&, const PropertyBag*) { return findAnim(pa.anim); },
                            events,
                            fired,
                            false,
                            dt,
                            texSize};
    std::vector<UIControl*> path;
    tickControl(c, pass, path, nullptr, true);
}

void tickPropertyAnims(UIControl& c, const ScopedAnimFn& findAnim, float dt, const std::vector<std::string>& events,
                       std::vector<std::string>* fired, const TexSizeFn& texSize) {
    const AnimTickPass pass{[&](PropertyAnim& pa, const UIControl& owner, const PropertyBag* item) -> const json* {
                                if (pa.scopedDef.is_null()) pa.scopedDef = findAnim(pa.anim, owner, item);
                                return pa.scopedDef.is_object() ? &pa.scopedDef : nullptr;
                            },
                            events,
                            fired,
                            true,
                            dt,
                            texSize};
    std::vector<UIControl*> path;
    tickControl(c, pass, path, nullptr, true);
}

bool propertyAnimsPlaying(const UIControl& root) { return playing(root, true); }

namespace {

AnimChange animsChange(const UIControl& c, bool shown, float dt) {
    shown = shown && c.common.visible;
    AnimChange most = AnimChange::None;
    for (const PropertyAnim& a : c.propertyAnims) {
        if (a.done) continue;
        // Its definition, as the tick reads it (written in place, or as resolved where it plays).
        const json* body = a.inlineDef.is_object() ? &a.inlineDef : a.scopedDef.is_object() ? &a.scopedDef : nullptr;
        if (!a.started) {
            // Waiting for its play event: no event, no change. Without one it waits only to be shown,
            // and starts on the tick that finds it shown.
            if (!body) return AnimChange::More;
            if (!strProp(*body, "play_event").empty() || !shown) continue;
            return AnimChange::More;
        }
        if (!body || !a.parsed) return AnimChange::More;
        const KeyframeAnim& def = a.parsed->def;
        const bool any = a.property == AnimatedProperty::Any;
        if (def.type == AnimType::FlipBook) {
            if (!c.sprite || (!any && a.property != AnimatedProperty::Uv)) continue; // (the tick turns nothing)
            // A flip book turns uv only; it ends (one pass, not looping) on the tick that finishes it.
            PropertyAnim::FlipBook next = a.flipBook.value_or(PropertyAnim::FlipBook{});
            stepFlipBook(def, next, dt);
            if (next.finished) return AnimChange::More;
            most = AnimChange::DrawOnly; // (hidden too: the tick turns it all the same)
            continue;
        }
        // A fade, a colour, a clip ratio, a uv slide or a wait changes only what is drawn while it
        // runs; the tick it ends on may chain, destroy or fire, so that tick lays out.
        const bool drawOnly = def.type == AnimType::Alpha || def.type == AnimType::Color ||
                              def.type == AnimType::Clip || def.type == AnimType::Uv || def.type == AnimType::Wait;
        if (!drawOnly) return AnimChange::More;
        RunningAnim run(def);
        if (!run.tick(a.startAlpha, a.elapsed + dt).running) return AnimChange::More;
        most = AnimChange::DrawOnly;
    }
    for (const UIControl& ch : c.children) {
        const AnimChange k = animsChange(ch, shown, dt);
        if (k == AnimChange::More) return k;
        if (k == AnimChange::DrawOnly) most = k;
    }
    return most;
}

} // namespace

AnimChange propertyAnimsChange(const UIControl& root, float dt) { return animsChange(root, true, dt); }

void UIAnimationComponent::play(const KeyframeAnim& first, const UIControl& control) {
    mStartAlpha = control.common.alpha;
    mCur.emplace(first);
    mLast = AnimOutput{};
}

bool UIAnimationComponent::tick(UIControl& control, float dt, const Resolve& resolve) {
    if (!mCur) return false;

    AnimOutput out = mCur->tick(mStartAlpha, dt);
    applyOutput(control, out, AnimatedProperty::Any);
    mLast = out;

    if (!out.running) { // finished this link of the chain
        const std::string next = mCur->def().next;
        if (!next.empty() && resolve) {
            if (const KeyframeAnim* nx = resolve(next)) {
                mCur.emplace(*nx); // the next anim ticks from elapsed 0 on the following frame
                return true;
            }
        }
        mCur.reset();
        return false;
    }
    return true;
}

} // namespace brera
