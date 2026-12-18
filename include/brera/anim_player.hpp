// Plays a UI animation sequence (a baked + flattened `ui/animation/sequences/*.js` timeline) as the
// engine does: every Command entry instantiates its `.uianimation` asset at the
// named state, and each asset layer (channel) becomes a temporary element — an image, a text or a
// custom renderer — positioned, scaled and faded by its sampled
// properties. The draw side is left to the caller (UiAnimElement → UI draw commands).
//
// How it behaves:
//   - every command is its own instance — the game creates an
//     entity per animation event, with no lookup by name (an item's Enter → Fly → Set chain hands over
//     through `end_at` markers, and each reward's "+N" count is its own text); with `end_at` it holds
//     its final pose until that marker fires; without, it lives until its serial step ends (the item's
//     name stays up until the item moves on to its row) or its state has played, whichever is later;
//   - a command without a `state` plays the asset's whole timeline (the XP orbs, the ruby);
//   - a command with a `control` ("(Unlock Banner)") animates that existing control: the layers its
//     `control_layers` map pose those controls in place ("this" = the control itself), the others
//     spawn as temporary elements anchored at the control's centre (poseControls); `control_layers`
//     alone map layers to controls anywhere on the screen;
//   - local time = (clock − start) · speed, sampled at state.start + min(local, duration) (a looping
//     command wraps within its state);
//   - property 0 translation, 1 scale, 2 opacity, 4 image resource (section 3 index), 6 = a custom-renderer
//     layer (the item / mob renderer, fed from the command's data); property 3, a rotation in degrees,
//     is stored in a few assets but playback never applies it, so nothing here turns;
//   - a spawned layer shows only while the timeline is inside its span; a span that starts after it
//     ends never shows;
//   - a layer may name an earlier layer as its parent: its transform is then carried through the
//     parent's (translation and scale; opacity stays the layer's own, so an invisible
//     grouping layer can still move visible children);
//   - key values come from the command's `data` (flag bit0, section 4 names; bit1 screen px → canvas;
//     bit2 relative to the previous key) — UiAnimChannel sampling with a data blob;
//   - units: the asset's authoring canvas in pixels — header words 2/3 (1125 × 2436, iPhone X; read
//     before as "subId"/"magic") — origin at the centre. Translations, data positions, element sizes
//     (the channel's a × b) and font sizes (the gated float) are all in these pixels; text alignment
//     is the gated byte (1 start, 3 centre), its colour the channel's name parameter.
#pragma once
#include "brera/base.hpp"
#include "brera/control.hpp"
#include "brera/draw.hpp"
#include "brera/sequence.hpp"
#include "brera/uianimation_asset.hpp"
#include "porta/lifetime.hpp"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace brera {
class PackSource;
}

namespace brera {

// Every `.uianimation` under `ui/animation/assets` of a pack stack, looked up by the sequences'
// `animation_name` ("tappable_reward/Tappable_Reward_Text", case-insensitive, no extension).
class UiAnimAssetLibrary {
public:
    static UiAnimAssetLibrary load(const std::vector<const PackSource*>& stack);
    const UiAnimationAsset* find(const std::string& animationName) const;
    // Seconds a command plays before a serial sequence moves on: the state's duration / speed.
    float stateDuration(const std::string& animationName, const std::string& state,
                        const std::string& endState = {}) const;
    // How long a flattened command plays in sequence time: its `time`, else its span, over its speed.
    float commandDuration(const SeqEntry& e) const;
    std::size_t size() const { return mAssets.size(); }

private:
    std::map<std::string, std::shared_ptr<UiAnimationAsset>> mAssets; // lowercased key
};

// The span a command plays: its named state, or — with no `state` — the asset's whole timeline
// (0 … the header duration). False when the asset has no such state.
// With `endState`, the span runs from `state`'s start through the end of `endState` (the parser's
// duration = endState.start − state.start + endState.duration).
bool resolveAnimState(const UiAnimationAsset& asset, const std::string& state, UiAnimState& out,
                      const std::string& endState = {});

// One element to draw this frame (screen space, logical pixels).
// A layer's 2D placement: scale, then translate.
struct UiAnimLayerTransform {
    Vec2 translation{0, 0};
    Vec2 scale{1, 1};
};

// The child's transform as seen from outside its parent: its offset is scaled by the parent before
// the parent's own offset is added, and the scales multiply.
UiAnimLayerTransform composeLayerTransform(const UiAnimLayerTransform& parent, const UiAnimLayerTransform& child);

struct UiAnimElement {
    enum class Kind { Image, Text, Custom } kind = Kind::Image;
    Vec2 centre{0, 0};
    Vec2 size{0, 0};       // image / custom rect size; text: font size in y
    float alpha = 1;
    Vec4 color{1, 1, 1, 1}; // tint / text colour
    std::string texture;    // Image
    std::string text;       // Text (data value, unlocalized)
    std::string font;
    int alignment = 0;      // Text: gated byte (1 start, 3 centre)
    bool shadow = false;    // Text: drawn with a drop shadow (the gated bool)
    const nlohmann::json* data = nullptr; // Custom: the command's data (item_id, item_aux, …)
    std::string layerName;  // the asset channel
    int order = 0;          // draw order (ascending)
};

class UiAnimSequencePlayer {
public:
    using EventFn = std::function<void(const SeqEntry&)>; // Sound / Haptic entries as they fire

    UiAnimSequencePlayer(const UiAnimAssetLibrary& lib PORTA_LIFETIMEBOUND, std::vector<SeqEntry> timeline);

    void update(float dt, const EventFn& onEvent = {});
    bool done() const { return mPlayer.done(); }
    float clock() const { return mPlayer.clock(); }
    float duration() const { return mPlayer.duration(); }

    // The live elements at the current clock, for a screenW × screenH logical screen.
    void emit(float screenW, float screenH, std::vector<UiAnimElement>& out) const;

    // Commands that target existing controls: pose their mapped controls in `root` (call each frame
    // after the screen's managed animations, before layout) and note each control's centre (its last
    // laid-out rect) as the anchor emit() places the command's other layers at.
    void poseControls(UIControl& root);

private:
    struct Instance {
        const UiAnimationAsset* asset = nullptr;
        UiAnimState state;
        float started = 0, speed = 1, scale = 1, animScale = 1;
        Vec2 positionOffset{0, 0};
        bool loop = false;
        int layer = 0;
        std::string endAt;
        float holdUntil = -1.0f; // the end of its serial step (sequence time)
        nlohmann::json data;
        bool hasPosition = false;
        Vec2 position{0, 0};
        int serial = 0; // creation order (stable draw order within a layer)
        std::string control;                             // "(<animation_name>)" or empty
        std::map<std::string, std::string> controlLayers; // asset channel → control ("this")
    };
    float instanceTime(const Instance& in) const; // the asset time to sample

    const UiAnimAssetLibrary& mLib;
    SequencePlayer mPlayer;
    std::map<int, Instance> mLive; // by creation serial: every command is its own instance
    std::map<std::string, Vec2> mAnchors; // control selector → centre (poseControls)
    int mSerial = 0;
};

// Draws a sequence's live elements: images and texts as UI draw commands (a text that is a loc key —
// "tappable_sequence.collected" — goes through `localize`), a custom-renderer layer through `custom`
// (the item / mob renderer: what it draws depends on the command's data). Layers start above
// `baseLayer`, rising with the element's order. An image whose texture has a nine-slice sidecar
// (`nineMeta`: a label plate) is drawn nine-sliced and point
// sampled like a JSON-UI sprite, its 9×9 texels kept crisp instead of stretched.
using AnimLocalizeFn = std::function<std::string(const std::string&)>;
using AnimCustomFn = std::function<void(const UiAnimElement& el, const LayoutRect& rect, std::vector<UIDrawCmd>& out)>;
void appendAnimElementDraws(const std::vector<UiAnimElement>& els, float screenW, int baseLayer,
                            const AnimLocalizeFn& localize, const AnimCustomFn& custom, const NineSliceMetaFn& nineMeta,
                            std::vector<UIDrawCmd>& out);

} // namespace brera
