// Screen animation managers — the `.uianimation` state layer that styles live controls.
//
// Minecraft Earth's packs drive many control "looks" not from JSON-UI properties but from compiled `.uianimation`
// assets posed by a small state machine. Three pack-side pieces:
//   ui/animation/managers/<screen>.json   — per screen (matched by the screen control's
//       `animation_name`, e.g. "Inventory Screen"): a list of
//       { controls: "(<animation_name>).children", animation_name: <asset>, controller_name,
//         control_layers: { <asset channel> : <control animation_name> } }.
//   ui/animation/controllers/<name>.json  — a state machine: states with an `animation` (a named
//       span of the asset timeline), `properties` gating ("selected" / "!selected" / "hover" /
//       "pressed"), a `default`, `loop`, `transitions` ({from, animation}: what plays on the way in
//       from that state), `triggers` (event → state) and `disable_property_transition`.
//   ui/animation/assets/<name>.uianimation — channels (one per layer) + named states (section 2).
// Each target control runs a live state machine: the state
// its properties satisfy is entered through the matching transition animation, then its own animation
// plays — once and holding its last frame, or looping — and each channel is applied to the control in
// the target's subtree whose `animation_name` the manager maps it to. E.g. the inventory slot: state "Deselected"
// (t=0.333) poses the "frame_selected" layer at alpha 0 (the selection frame hidden) and the "item" layer at scale 0.85
// — exactly how the device shows an unselected slot.
//
// Applied: property 0 = translation (render-time, device px → UI units at 1/3), 1 = scale
// (confirmed) and 2 = alpha (pinned from the data: every asset's comp-2 group is a 0/1
// visibility curve, e.g. frame_selected 0→1 across "Select"). All are render transforms on top of
// layout, not layout changes.
// Built-in triggers: onSelect / onDeselect / onHoverStart / onHoverEnd / onPress (property edges), onEnter (the
// state machine's first frame), onAnimationFinished; any other name comes from a sequence's
// `trigger_event`. A machine starts settled in its first state (no replay of a non-looping state).
// Not modeled: onStateEnter/onStateExit forceProperty (only button_group uses it; no manager does).
#pragma once

#include "brera/control.hpp"
#include "brera/uianimation_asset.hpp"

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace brera {
class PackSource;
}

namespace brera {

// One controller state (controllers/*.json "states").
struct AnimControllerState {
    std::string name;
    std::string animation; // the asset state (timeline span) this state poses
    bool isDefault = false;
    // "selected" → requires the property true; "!selected" → requires it false.
    std::vector<std::pair<std::string, bool>> properties;
    // Trigger → next state (ruby_balance_controller, map_avatar_frame, no_hover_button_group's
    // onBreakTriggered). "onAnimationFinished" fires when this state's animation has played.
    std::map<std::string, std::string> triggers;
    bool loop = false; // the animation wraps instead of holding its last frame
    bool disablePropertyTransition = false; // property changes don't leave this state (Break)
    // {from state, animation}: entering this state from `from` first plays that asset state.
    std::vector<std::pair<std::string, std::string>> transitions;
};

struct AnimController {
    std::vector<AnimControllerState> states;
    // Any state is gated by properties: the machine follows them (else only triggers move it).
    bool propertyDriven = false;
    const AnimControllerState* state(const std::string& name) const {
        for (const AnimControllerState& s : states)
            if (s.name == name) return &s;
        return nullptr;
    }
    const AnimControllerState* defaultState() const {
        for (const AnimControllerState& s : states)
            if (s.isDefault) return &s;
        return states.empty() ? nullptr : &states.front();
    }
    // The first state whose properties all hold (a property reads false when absent), else the
    // default state, else null. `prop(name)` reports a control property.
    template <typename PropFn>
    const AnimControllerState* select(PropFn prop) const {
        const AnimControllerState* def = nullptr;
        for (const AnimControllerState& s : states) {
            if (s.isDefault && !def) def = &s;
            if (s.properties.empty()) continue;
            bool all = true;
            for (const auto& [name, want] : s.properties)
                if (prop(name) != want) {
                    all = false;
                    break;
                }
            if (all) return &s;
        }
        return def;
    }
};

// One managers/*.json "animations" entry.
struct ManagedAnimation {
    // selector: "(<animation_name>).children" or "(<animation_name>)"; a singular "control": <name>
    // reads as "(<name>)".
    std::string controls;
    std::string asset; // ui/animation/assets/<asset>.uianimation
    std::string controller; // ui/animation/controllers/<controller>.json
    std::map<std::string, std::string> controlLayers; // asset channel → control animation_name ("this" = the target)
};

struct AnimManager {
    std::string screenName; // managed_screen_name — the screen control's animation_name
    std::vector<ManagedAnimation> animations;
};

// Loads managers eagerly and controllers/assets lazily from a pack stack (first pack wins).
class AnimationLibrary {
public:
    explicit AnimationLibrary(std::vector<const PackSource*> packs);

    const AnimManager* managerFor(const std::string& screenAnimationName) const;
    const AnimController* controller(const std::string& name);
    const UiAnimationAsset* asset(const std::string& name);
    size_t managerCount() const { return mManagers.size(); }

    // A trigger event (a sequence's `trigger_event`, e.g. RubyPanelEnter) moves every live state
    // machine whose current state lists it; tick advances the clocks, finishes transitions into their
    // state's animation and follows "onAnimationFinished".
    void fireTrigger(const std::string& event) { mPendingTriggers.push_back(event); }
    void tick(float dt);

    // The live state machine of one manager target (created on first use).
    struct ControllerState {
        const AnimController* controller = nullptr;
        const UiAnimationAsset* asset = nullptr;
        std::string state; // the controller state
        std::string playing; // the asset state playing: a transition, or the state's animation
        bool inTransition = false;
        float time = 0.0f; // seconds into `playing`
        bool selected = false, hover = false, pressed = false; // last seen (edge triggers)
        void enter(const std::string& to); // enter `to` (through its transition from the current state)
        void trigger(const std::string& event); // the current state's trigger, if it has it
        bool pose(float& t) const; // the asset time to sample; false = no animation
    };
    // `key` identifies the target (screen + manager entry + target index); null when new.
    ControllerState* controllerState(const std::string& key);
    ControllerState& createControllerState(const std::string& key, const AnimController& ctl,
                                           const UiAnimationAsset& asset);

private:
    std::map<std::string, ControllerState> mStates;
    std::vector<std::string> mPendingTriggers;
    std::vector<const PackSource*> mPacks;
    std::vector<AnimManager> mManagers;
    std::map<std::string, std::unique_ptr<AnimController>> mControllers; // null = missing
    std::map<std::string, std::unique_ptr<UiAnimationAsset>> mAssets; // null = missing
};

// Parse helpers (exposed for tests).
AnimManager parseAnimManager(const nlohmann::json& j);
AnimController parseAnimController(const nlohmann::json& j);

// Poses every control a screen's manager targets: finds the manager for `root`'s animation_name,
// resolves each entry's targets, feeds each target's state machine its properties (the control bag's
// "#<name>", e.g. #selected, else the control's selected flag / button hover / pressed state), samples
// the asset where the machine is, and writes translation / alpha (`common.alpha`) / scale
// (`renderScale` about the channel's base pivot) onto the mapped controls. Call after bindings
// (properties are bound) each frame; AnimationLibrary::tick advances time. Returns controls posed.
size_t applyManagedAnimations(UIControl& root, AnimationLibrary& lib);

// Shared with sequences that animate existing controls (UiAnimSequencePlayer::poseControls):
// "(<animation_name>)" / "(<animation_name>).children" → the controls; one channel's pose at asset
// time `t` onto a control.
std::vector<UIControl*> resolveControlSelector(UIControl& root, const std::string& selector);
UIControl* findControlByAnimationName(UIControl& c, const std::string& name);
void poseControlFromChannel(UIControl& target, const UiAnimChannel& ch, float t);

} // namespace brera
