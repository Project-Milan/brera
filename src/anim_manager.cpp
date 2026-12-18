#include "brera/anim_manager.hpp"

#include "brera/log.hpp"
#include "brera/pack_source.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>

namespace brera {
namespace {

constexpr uint32_t kNoGroup = 0xffffffffu;

std::string animationNameOf(const UIControl& c) {
    auto it = c.props.find("animation_name");
    return it != c.props.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

// A controller property as the control reports it: its bag "#<name>" (a bound value, e.g.
// #selected ← #is_selected), else the modeled common flag, else false.
bool controlProperty(const UIControl& c, const std::string& name) {
    if (const PropertyBag::Value* v = c.bag.get("#" + name)) {
        if (v->is_boolean()) return v->get<bool>();
        if (v->is_number()) return v->get<double>() != 0.0;
    }
    if (name == "selected") return c.common.selected;
    if (name == "enabled") return c.common.enabled;
    if (name == "hover") return c.buttonState == ButtonState::Hover;
    if (name == "pressed") return c.buttonState == ButtonState::Pressed;
    return false;
}

// Samples channel component `prop` at `t`. Returns false when the channel doesn't animate it.
bool sampleComponent(const UiAnimChannel& ch, int prop, float t, float& x, float& y) {
    const UiAnimComponent& comp = ch.components[prop];
    if (!comp.present || comp.groupA == kNoGroup || comp.groupA >= ch.groups.size()) return false;
    const UiAnimGroup& g = ch.groups[comp.groupA];
    if (g.kind == 1) {
        g.sampleVec2(t, x, y);
    } else if (g.kind == 0) {
        x = g.sampleScalar(t);
        y = x;
        if (comp.groupB != kNoGroup && comp.groupB < ch.groups.size()) y = ch.groups[comp.groupB].sampleScalar(t);
    } else {
        return false; // kind 2: a handle (resource/variable ref), not a numeric pose
    }
    return true;
}

constexpr int kPropTranslation = 0;
constexpr int kPropScale = 1;
constexpr int kPropAlpha = 2;

// Translation curves are authored in device pixels: the game scales the
// sampled translation by a screen factor that comes out at 1/3 — the
// phone pixel ratio — against device captures, independently for two assets with different bases
// (inventory_slot's stack count and slot_animations' hotbar count + durability bar).
constexpr float kTranslationScale = 1.0f / 3.0f;

} // namespace

UIControl* findControlByAnimationName(UIControl& c, const std::string& name) {
    if (animationNameOf(c) == name) return &c;
    for (UIControl& k : c.children)
        if (UIControl* f = findControlByAnimationName(k, name)) return f;
    return nullptr;
}

void poseControlFromChannel(UIControl& target, const UiAnimChannel& ch, float t) {
    float x = 0.0f, y = 0.0f;
    if (sampleComponent(ch, kPropTranslation, t, x, y))
        target.renderTranslate = {x * kTranslationScale, y * kTranslationScale};
    if (sampleComponent(ch, kPropAlpha, t, x, y)) target.common.alpha = x;
    if (sampleComponent(ch, kPropScale, t, x, y)) {
        target.renderScale = {x, y};
        target.renderPivot = {ch.base[0], ch.base[1]};
    }
}

std::vector<UIControl*> resolveControlSelector(UIControl& root, const std::string& selector) {
    std::vector<UIControl*> out;
    if (selector.size() < 2 || selector.front() != '(') return out;
    const size_t close = selector.find(')');
    if (close == std::string::npos) return out;
    UIControl* anchor = findControlByAnimationName(root, selector.substr(1, close - 1));
    if (!anchor) return out;
    if (selector.compare(close + 1, std::string::npos, ".children") == 0) {
        for (UIControl& k : anchor->children) out.push_back(&k);
    } else {
        out.push_back(anchor);
    }
    return out;
}

AnimManager parseAnimManager(const nlohmann::json& j) {
    AnimManager m;
    m.screenName = j.value("managed_screen_name", std::string{});
    for (const auto& a : j.value("animations", nlohmann::json::array())) {
        ManagedAnimation ma;
        ma.controls = a.value("controls", std::string{});
        if (ma.controls.empty() && a.contains("control") && a["control"].is_string())
            ma.controls = "(" + a["control"].get<std::string>() + ")";
        ma.asset = a.value("animation_name", std::string{});
        ma.controller = a.value("controller_name", std::string{});
        const nlohmann::json layers = a.value("control_layers", nlohmann::json::object());
        for (const auto& [k, v] : layers.items())
            if (v.is_string()) ma.controlLayers[k] = v.get<std::string>();
        m.animations.push_back(std::move(ma));
    }
    return m;
}

AnimController parseAnimController(const nlohmann::json& j) {
    AnimController c;
    const nlohmann::json states = j.value("states", nlohmann::json::object());
    for (const auto& [name, s] : states.items()) {
        AnimControllerState st;
        st.name = name;
        st.animation = s.value("animation", std::string{});
        st.isDefault = s.value("default", false);
        for (const auto& p : s.value("properties", nlohmann::json::array())) {
            if (!p.is_string()) continue;
            std::string ps = p.get<std::string>();
            const bool negated = !ps.empty() && ps.front() == '!';
            st.properties.emplace_back(negated ? ps.substr(1) : ps, !negated);
        }
        const nlohmann::json triggers = s.value("triggers", nlohmann::json::object()); // kept alive for items()
        for (const auto& [ev, to] : triggers.items())
            if (to.is_string()) st.triggers[ev] = to.get<std::string>();
        st.loop = s.value("loop", false);
        st.disablePropertyTransition = s.value("disable_property_transition", false);
        for (const auto& tr : s.value("transitions", nlohmann::json::array()))
            if (tr.is_object() && tr.contains("from") && tr["from"].is_string())
                st.transitions.emplace_back(tr["from"].get<std::string>(), tr.value("animation", std::string{}));
        c.propertyDriven |= !st.properties.empty();
        c.states.push_back(std::move(st));
    }
    return c;
}

AnimationLibrary::AnimationLibrary(std::vector<const PackSource*> packs) : mPacks(std::move(packs)) {
    for (const PackSource* p : mPacks)
        for (const std::string& rel : p->list("ui/animation/managers", ".json")) {
            try {
                AnimManager m = parseAnimManager(p->readJson(rel));
                if (!m.screenName.empty() && !managerFor(m.screenName)) mManagers.push_back(std::move(m));
            } catch (const std::exception& e) {
                PORTA_WARN(kAnimLog, "{}: malformed, skipped: {}", rel, e.what());
            }
        }
}

const AnimManager* AnimationLibrary::managerFor(const std::string& screenAnimationName) const {
    for (const AnimManager& m : mManagers)
        if (m.screenName == screenAnimationName) return &m;
    return nullptr;
}

const AnimController* AnimationLibrary::controller(const std::string& name) {
    auto it = mControllers.find(name);
    if (it != mControllers.end()) return it->second.get();
    std::unique_ptr<AnimController> c;
    const std::string rel = "ui/animation/controllers/" + name + ".json";
    for (const PackSource* p : mPacks) {
        if (!p->exists(rel)) continue;
        try {
            c = std::make_unique<AnimController>(parseAnimController(p->readJson(rel)));
        } catch (const std::exception& e) {
            PORTA_WARN(kAnimLog, "{}: malformed, skipped: {}", rel, e.what());
        }
        break;
    }
    return (mControllers[name] = std::move(c)).get();
}

const UiAnimationAsset* AnimationLibrary::asset(const std::string& name) {
    auto it = mAssets.find(name);
    if (it != mAssets.end()) return it->second.get();
    std::unique_ptr<UiAnimationAsset> a;
    const std::string rel = "ui/animation/assets/" + name + ".uianimation";
    for (const PackSource* p : mPacks) {
        if (!p->exists(rel)) continue;
        try {
            const std::string bytes = p->readText(rel);
            UiAnimationAsset parsed = parseUiAnimation(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size());
            if (parsed.valid) a = std::make_unique<UiAnimationAsset>(std::move(parsed));
        } catch (const std::exception& e) {
            PORTA_WARN(kAnimLog, "{}: malformed, skipped: {}", rel, e.what());
        }
        break;
    }
    return (mAssets[name] = std::move(a)).get();
}

void AnimationLibrary::ControllerState::enter(const std::string& to) {
    const AnimControllerState* next = controller->state(to);
    if (!next) return;
    PORTA_DEBUG(kAnimLog, "state {} -> {}", state, to);
    playing = next->animation;
    inTransition = false;
    for (const auto& [from, anim] : next->transitions)
        if (from == state && !anim.empty()) {
            playing = anim;
            inTransition = true;
            break;
        }
    state = to;
    time = 0.0f;
}

void AnimationLibrary::ControllerState::trigger(const std::string& event) {
    const AnimControllerState* cur = controller->state(state);
    if (!cur) return;
    auto to = cur->triggers.find(event);
    if (to != cur->triggers.end()) enter(to->second);
}

bool AnimationLibrary::ControllerState::pose(float& t) const {
    const UiAnimState* span = asset->stateByName(playing);
    if (!span) return false; // a state without an animation leaves the controls as authored
    const AnimControllerState* cur = controller->state(state);
    float local = std::min(time, span->duration);
    if (!inTransition && cur && cur->loop && span->duration > 0.0f) local = std::fmod(time, span->duration);
    t = span->start + local;
    return true;
}

AnimationLibrary::ControllerState* AnimationLibrary::controllerState(const std::string& key) {
    auto it = mStates.find(key);
    return it == mStates.end() ? nullptr : &it->second;
}

AnimationLibrary::ControllerState& AnimationLibrary::createControllerState(const std::string& key,
                                                                           const AnimController& ctl,
                                                                           const UiAnimationAsset& asset) {
    ControllerState& s = mStates[key];
    s.controller = &ctl;
    s.asset = &asset;
    return s;
}

void AnimationLibrary::tick(float dt) {
    for (auto& [key, s] : mStates) {
        s.time += dt;
        for (const std::string& ev : mPendingTriggers) s.trigger(ev);
        // A transition hands over to its state's animation; a played (non-looping) state follows
        // onAnimationFinished — a zero-length Set passes straight on. Bounded against empty cycles.
        for (int hop = 0; hop < 8; ++hop) {
            const AnimControllerState* cur = s.controller->state(s.state);
            if (!cur) break;
            const UiAnimState* span = s.asset->stateByName(s.playing);
            const float dur = span ? span->duration : 0.0f;
            if (s.time < dur) break;
            if (s.inTransition) {
                s.time -= dur;
                s.inTransition = false;
                s.playing = cur->animation;
                continue;
            }
            if (cur->loop) break;
            auto next = cur->triggers.find("onAnimationFinished");
            if (next == cur->triggers.end()) break;
            const float left = s.time - dur;
            s.enter(next->second);
            s.time = left;
        }
    }
    mPendingTriggers.clear();
}

size_t applyManagedAnimations(UIControl& root, AnimationLibrary& lib) {
    const AnimManager* m = lib.managerFor(animationNameOf(root));
    if (!m) return 0;
    size_t posed = 0;
    for (size_t mi = 0; mi < m->animations.size(); ++mi) {
        const ManagedAnimation& ma = m->animations[mi];
        const UiAnimationAsset* asset = lib.asset(ma.asset);
        const AnimController* ctl = lib.controller(ma.controller);
        if (!asset || !ctl) continue;
        const std::vector<UIControl*> targets = resolveControlSelector(root, ma.controls);
        for (size_t ti = 0; ti < targets.size(); ++ti) {
            UIControl* target = targets[ti];
            const bool sel = controlProperty(*target, "selected"), hov = controlProperty(*target, "hover"),
                       prs = controlProperty(*target, "pressed");
            auto prop = [&](const std::string& p) { return controlProperty(*target, p); };
            const std::string key = m->screenName + "|" + std::to_string(mi) + "|" + std::to_string(ti);
            AnimationLibrary::ControllerState* s = lib.controllerState(key);
            if (!s) {
                // First sight: settled in the state the properties pick (a loop starts at its top),
                // then onEnter.
                s = &lib.createControllerState(key, *ctl, *asset);
                const AnimControllerState* first = ctl->propertyDriven ? ctl->select(prop) : ctl->defaultState();
                if (first) {
                    s->state = first->name;
                    s->playing = first->animation;
                    const UiAnimState* span = asset->stateByName(first->animation);
                    s->time = (first->loop || !span) ? 0.0f : span->duration;
                }
                s->selected = sel;
                s->hover = hov;
                s->pressed = prs;
                s->trigger("onEnter");
                PORTA_DEBUG(kAnimLog, "new {} {} state={} playing={} loop={}", key, ma.asset, s->state, s->playing,
                            ctl->state(s->state) ? static_cast<int>(ctl->state(s->state)->loop) : -1);
            } else {
                // Property edges are triggers; then the properties pick the state (unless it opts out).
                if (sel != s->selected) s->trigger(sel ? "onSelect" : "onDeselect");
                if (hov != s->hover) s->trigger(hov ? "onHoverStart" : "onHoverEnd");
                if (prs && !s->pressed) s->trigger("onPress"); // triggered_enter_press_controller's Set → Press
                s->selected = sel;
                s->hover = hov;
                s->pressed = prs;
                const AnimControllerState* cur = ctl->state(s->state);
                if (ctl->propertyDriven && !(cur && cur->disablePropertyTransition))
                    if (const AnimControllerState* want = ctl->select(prop); want && want->name != s->state)
                        s->enter(want->name);
            }
            float t = 0.0f;
            if (!s->pose(t)) continue;
            for (const UiAnimChannel& ch : asset->channels) {
                auto layer = ma.controlLayers.find(ch.name);
                if (layer == ma.controlLayers.end()) continue;
                UIControl* c = layer->second == "this" ? target : findControlByAnimationName(*target, layer->second);
                if (c) {
                    poseControlFromChannel(*c, ch, t);
                    ++posed;
                }
            }
        }
    }
    return posed;
}

} // namespace brera
