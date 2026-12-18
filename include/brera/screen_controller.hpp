// JSON-UI screen controller interface. The game implements this to feed the
// UI: it pushes "#name" → value pairs into the screen's global PropertyBag each frame
// (once when the screen opens, then per frame), and answers `view` bindings that set invoke_screen_controller.
#pragma once
#include "brera/draw.hpp"
#include "brera/interaction.hpp"
#include "brera/property_bag.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace brera {

// A collection is an ordered list of items; each item is a bag of "#name" -> value pairs read by the
// `collection`-type bindings inside a grid/factory's item template.
using Collection = std::vector<PropertyBag>;

class ScreenController {
public:
    virtual ~ScreenController() = default;

    // Push constant and per-frame screen variables into the global bag. Called before the
    // binding pump each update.
    virtual void addStaticScreenVars(PropertyBag& globals) { (void)globals; }

    // For a `view` binding with invoke_screen_controller: compute the value of the named
    // source property. Return false if not handled (binding then resolves to null).
    virtual bool getControllerValue(const std::string& property, PropertyBag::Value& out) {
        (void)property;
        (void)out;
        return false;
    }

    // An interactive control was activated (tapped/clicked or focus-confirmed). The action
    // carries the logical to_button_id from its button_mappings (`buttonId`, "" if none), the control
    // that fired + its ancestor path, and — inside a list — the item's `collectionIndex`. The engine
    // routes `button.*` ids to the active screen controller (registerButtonInteractedHandler) and some
    // to global screen navigation. Return true if handled. Default: ignore.
    virtual bool onButton(const UiAction& action) {
        (void)action;
        return false;
    }

    // Per-frame update, with the frame time in seconds.
    virtual void tick(float dt) { (void)dt; }

    // After the screen's managed animations, before layout: pose the existing controls the
    // controller's running sequences animate (UiAnimSequencePlayer::poseControls).
    virtual void poseControls(UIControl& root) { (void)root; }

    // The screen's tree, laid out this frame (rects solved) — e.g. to read the positions of the controls a
    // sequence animates towards.
    virtual void onLayout(UIControl& root) { (void)root; }

    // Draw commands the controller adds over its screen this frame (w×h logical px) — e.g. the UI
    // animation elements a sequence spawns, which belong to no control in the screen's tree.
    virtual void emitOverlay(float w, float h, std::vector<UIDrawCmd>& out) {
        (void)w;
        (void)h;
        (void)out;
    }

    // Changes whenever anything the controller publishes (its values, its collections) changes, so a
    // host can keep a screen laid out while it stays the same; nullopt (the default): unknown, the
    // screen is bound and laid out again every frame.
    virtual std::optional<uint64_t> revision() const { return std::nullopt; }

    // The controller asks to close its screen (the engine's close-screen request); the host pops it.
    virtual bool wantsClose() const { return false; }

    // A slider moved: `sliderName` is its slider_name, `value` the new 0..1 value.
    virtual void onSlider(const std::string& sliderName, float value) {
        (void)sliderName;
        (void)value;
    }

    // Navigation the controller asks for in response to input: a screen to push (by registered name)
    // or a pop. The host consumes it (takeNavRequest) after routing the frame's actions — the engine's
    // controllers push screens from their button handlers (e.g. the making hub → crafting).
    struct NavRequest {
        std::string push; // screen to open ("" = none)
        bool pop = false; // close this screen
        bool root = false; // `push` replaces the whole stack (sign-in → the home screen)
    };
    std::optional<NavRequest> takeNavRequest() { return std::exchange(mNav, std::nullopt); }
    // The UI sounds a handler played, by sound id name,
    // and an edit box it asked to give the keyboard to (by text_box_name). The host takes both after
    // routing the frame's actions.
    std::vector<std::string> takeSounds() { return std::exchange(mSounds, {}); }
    std::string takeTextFocus() { return std::exchange(mTextFocus, {}); }

protected:
    void requestPush(std::string screen) { mNav = NavRequest{std::move(screen), false}; }
    void requestPop() { mNav = NavRequest{{}, true}; }
    void playSound(std::string name) { mSounds.push_back(std::move(name)); }
    void focusTextBox(std::string textBoxName) { mTextFocus = std::move(textBoxName); }
    void requestRoot(std::string screen) { mNav = NavRequest{std::move(screen), false, true}; }

public:
    // The collection backing a grid/factory whose collection_name is `name`, or null when
    // this controller supplies no such collection (the grid then expands to zero items). `name` is
    // the resolved collection_name as written on the grid (e.g. "#inventory_items").
    virtual const Collection* getCollection(const std::string& name) {
        (void)name;
        return nullptr;
    }

private:
    std::optional<NavRequest> mNav;
    std::vector<std::string> mSounds;
    std::string mTextFocus;
};

// A concrete controller backed by a settable value bag — the game pushes "#name" → value via
// set(), and each frame addStaticScreenVars copies them into the screen globals (and view
// bindings read them back). The minimal bridge from live game/ECS/REST state to the UI; richer
// per-screen controllers subclass
// ScreenController directly.
class BasicScreenController : public ScreenController {
public:
    void set(const std::string& name, PropertyBag::Value v) { mVars.set(name, std::move(v)); }
    bool has(const std::string& name) const { return mVars.has(name); }
    const PropertyBag& vars() const { return mVars; }

    // Provide (or replace) a collection backing a grid/factory of the given collection_name.
    void setCollection(const std::string& name, Collection items) {
        Collection& c = mCollections[name];
        if (c == items) return;
        c = std::move(items);
        ++mCollectionsVersion;
    }
    std::optional<uint64_t> revision() const override { return mVars.changeVersion() + mCollectionsVersion; }

    void addStaticScreenVars(PropertyBag& globals) override {
        for (const auto& kv : mVars.values()) globals.set(kv.first, kv.second);
    }
    bool getControllerValue(const std::string& property, PropertyBag::Value& out) override {
        if (const PropertyBag::Value* v = mVars.get(property)) {
            out = *v;
            return true;
        }
        return false;
    }
    const Collection* getCollection(const std::string& name) override {
        auto it = mCollections.find(name);
        return it == mCollections.end() ? nullptr : &it->second;
    }

private:
    PropertyBag mVars;
    std::map<std::string, Collection> mCollections;
    uint64_t mCollectionsVersion = 0;
};

} // namespace brera
