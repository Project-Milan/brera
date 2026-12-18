// JSON-UI control tree + components. A `UIControl` is the renderer-agnostic
// equivalent of the engine's component-based control: a common block
// plus a LayoutComponent (always) and type-specific components (Sprite/Text/StackPanel/
// Grid) and a binding list. Built from a UIResolvedDef by the factory. Property values
// are already variable-substituted; this layer parses them into typed fields. Size/
// offset tokens are parsed to typed dimensions here; resolving them to pixels is the layout's job, and
// evaluating bindings the binding pass's.
#pragma once
#include "brera/base.hpp"
#include "brera/property_bag.hpp"
#include "brera/types.hpp"

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace brera {

// --- Layout dimensions (the JSON-UI size/offset grammar) --------------
enum class DimUnit : uint8_t {
    Pixels,            // bare number
    PercentParent,     // "N%"
    PercentContent,    // "N%c"   — percent of content (children) extent
    PercentContentMax, // "N%cm"  — percent of max content extent
    PercentSiblingMax, // "N%sm"  — percent of the largest (visible) sibling's extent
    PercentX,          // "N%x"   — percent of this control's own width
    PercentY,          // "N%y"   — percent of this control's own height
    Fill,              // "fill"  — remaining space in a stack panel
    Default,           // "default" / unspecified — the type's natural size
};
struct LayoutDim {
    float value = 0.0f;              // the number before the unit (percent amount, or pixels)
    DimUnit unit = DimUnit::Default;
    float addPixels = 0.0f;          // additive pixel constant, e.g. the "- 4px" in "100% - 4px"
};
struct LayoutVec2 {
    LayoutDim x, y;
};

// 9-grid anchor points; index 4 (center) is the engine default (getAsAnchorPoint).
enum class AnchorPoint : uint8_t {
    TopLeft = 0,
    TopMiddle,
    TopRight,
    LeftMiddle,
    Center,
    RightMiddle,
    BottomLeft,
    BottomMiddle,
    BottomRight,
};

// --- Components -------------------------------------------------------------------------
// Common properties every control carries.
struct ControlCommon {
    int layer = 0;
    bool visible = true;
    bool enabled = true;
    bool selected = false;
    float alpha = 1.0f;
    bool propagateAlpha = false;
    bool clipsChildren = false;
    bool allowClipping = true;
};

struct LayoutComponent {
    AnchorPoint anchorFrom = AnchorPoint::Center;
    AnchorPoint anchorTo = AnchorPoint::Center;
    LayoutVec2 size;                 // default: {Default, Default}
    LayoutVec2 offset{{0, DimUnit::Pixels}, {0, DimUnit::Pixels}};
    LayoutVec2 minSize, maxSize;
    bool contained = false;
    bool draggable = false;
    bool followsCursor = false;
    bool screenFillUp = false, screenFillDown = false, screenFillLeft = false, screenFillRight = false;
    // Bedrock's newer stack/layout mode flag. Parsed and modelled; the solver's `default` sizing
    // already fills the parent box (the behaviour this flag gated in the engine), so it is not
    // separately consumed today.
    bool useNewLayout = false;
    bool inheritMaxSiblingWidth = false, inheritMaxSiblingHeight = false;
    float inheritedWidthScalar = 1.0f, inheritedHeightScalar = 1.0f;
};

// An image control's sprite.
struct SpriteComponent {
    std::string texture;                  // pack-relative path, no extension
    Vec4 color{1, 1, 1, 1};
    std::optional<Vec2> uv;               // source-rect origin, pixels
    std::optional<Vec2> uvSize;           // source-rect size, pixels
    // Flip-book frame selector (0..1), from a bound #animation_percent. When the texture is a
    // flip-book (an `<texture>.json` animation sidecar), applyFlipBookFrames turns this into a uv /
    // uvSize sub-rect that shows one frame — e.g. the GPS compass is a 32-frame atlas indexed by the
    // heading (#gps_compass_degrees → #animation_percent), so percent 0 = frame 0 = north.
    std::optional<float> animationPercent;
    std::vector<float> ninesliceSize;     // [] / [all] / [l,t,r,b]
    std::string clipDirection;            // the side that stays put as #clip_ratio cuts the image
    float clipRatio = 0.0f;               // fraction of the image cut away (0 = whole, 1 = none)
    bool tiled = false;
    Vec2 tiledScale{1.0f, 1.0f};          // tiled: per-axis tile-size multiplier (× source size)
    bool fill = false;
    bool keepRatio = false;
    bool grayscale = false;
    bool bilinear = false;
};

// A label control's text.
struct TextComponent {
    std::string text;              // literal or a localization key
    std::string variable;          // the factory variable ("$actionbar_text") the text came from, if any
    Vec4 color{1, 1, 1, 1};
    std::string fontType;          // "default" / "smooth" / "rune" / a pack font's name / …
    std::string fontSize;          // "small" / "normal" / "large" / "extra_large"
    float fontScaleFactor = 1.0f;
    std::string textAlignment;     // "left" / "center" / "right"
    int overrideHeight = 0;        // override_height: font scale = this / (font scaleFactor · 8)
    bool shadow = false;
    Vec4 shadowColor{0, 0, 0, 1};  // shadow_color (default black)
    Vec2 shadowOffset{0.65f, 0.65f}; // shadow_offset (default 0.65)
    bool localize = true;
    bool hideHyphen = false;
    std::optional<Vec4> lockedColor;
    // Layout output, not authored: the width the text word-wraps at,
    // written by solveLayout. kNoWrapWidth (32767) = no wrapping.
    float wrapWidth = 32767.0f;
    // animate_text: the text types out, per_character_delay seconds a character (bytes of the shown
    // text, as TextComponent counts them); updateAnimatedText advances it. Runtime state: how much is
    // shown, and of which text (a new text starts over).
    bool animateText = false;
    float perCharacterDelay = 0.0f;
    size_t shownBytes = 0;
    std::string animatedText;
};

enum class Orientation : uint8_t { Vertical, Horizontal };
struct StackPanelComponent {
    Orientation orientation = Orientation::Vertical;
};

struct GridComponent {
    std::string collectionName;
    std::optional<std::array<int, 2>> gridDimensions; // [cols, rows]
    std::string gridDimensionBinding;
    std::string gridItemTemplate;
    int maximumGridItems = -1;
    std::string gridFillDirection;
    std::string gridRescalingType;
    // type "graph" (a kind of grid): each item's #graph_connections lists the
    // items it joins, drawn as `connectionTemplate` lines `connectionSize` px wide between centres.
    std::string connectionTemplate;
    float connectionSize = 0.0f;
    std::shared_ptr<const struct UIControl> connection; // the built template (expandCollections)
    // A long list builds only the entries near what its scroll view shows: the rest are counted (for
    // the list's length) but have no controls. entryCount: the entries its collection holds (-1: as
    // many as it has children); windowFirst: the first built entry's index; the wanted window is what
    // the last layout found in view, taken up at the next expansion (count -1: not known yet).
    int entryCount = -1;
    int windowFirst = 0;
    int wantedFirst = 0, wantedCount = -1;
};

// One binding of a control.
struct Binding {
    std::string bindingName;          // source: #name or an expression, e.g. "(not #x)"
    std::string bindingNameOverride;  // target control property: #visible, #text, …
    std::string bindingType;          // "global" / "view" / "collection" / "none"
    std::string bindingCondition;     // "always" / "visible" / "once" / "always_when_visible"
    std::string bindingCollectionName;
    std::string bindingValue;         // the literal/expression source for static (type "none") bindings
    std::string sourcePropertyName, targetPropertyName, sourceControlName;
    bool invokeScreenController = false;
};

// --- Interaction components (button / input / focus) --------
// A button's visual state: exactly one of its four named child controls is shown at a time
// (default_control / hover_control / pressed_control / locked_control). The
// interaction layer (ui_interaction) derives this each frame from pointer + focus + `enabled`.
enum class ButtonState : uint8_t { Default, Hover, Pressed, Locked };

// A button. The four strings name CHILD controls (local names) swapped by
// state; the values are the usual button defaults. `consumeEvents` mirrors the
// game's flag (a pressed button swallows the event).
// An edit_box: a tap focuses it and typed text edits it; each change goes to the
// screen as a text-changed event named by its text_box_name, carrying the text. The text shows in its
// text_control's #item_name (the label the template binds to the screen's value), with a caret while
// focused. Runtime state below the authored fields.
struct EditBoxComponent {
    std::string textBoxName;             // text_box_name ("#modal_text_input")
    std::string textControl = "display_text";
    std::string textType = "ExtendedASCII"; // text_type: NumberChars takes digits only
    int maxLength = 14;                  // max_length, in characters
    bool multiline = false;              // enabled_newline: Enter breaks the line instead of leaving
    std::string text;                    // the text being edited (while focused)
    bool focused = false;
    float caretTime = 0.0f;
};

struct ButtonComponent {
    std::string defaultControl = "default";
    std::string hoverControl = "hover";
    std::string pressedControl = "pressed";
    std::string lockedControl = "locked";
    bool consumeEvents = true;
};

// One entry of a control's `button_mappings`. Maps an incoming
// logical input id to the action id a screen controller handles.
struct ButtonMapping {
    std::string fromButtonId;   // e.g. "button.menu_select"
    std::string toButtonId;     // the logical action, e.g. "button.hide_merl_dialog" ("" = none)
    std::string mappingType;    // "pressed" / "focused" / "double_click" / "global" / …
};

// Input (attached to button + input_panel). The abstract input-mapping layer:
// which logical inputs this control answers, and whether it swallows them.
struct InputComponent {
    std::vector<ButtonMapping> buttonMappings;
    bool cancelAllInput = false;    // input_panel that swallows everything beneath it (modal scrim)
    bool alwaysListenToInput = false;
    bool consumeEvent = true;
    // `gesture_tracking_button`: while a press that
    // landed on this control is held, pointer motion is published into its bag as #gesture_delta_source
    // = 3 + #gesture_mouse_delta_x/_y (logical px); the release writes source 1 and zero deltas. The
    // buildplate / paper doll renderers turn it into drag-to-rotate. Empty = no gesture tracking.
    std::string gestureTrackingButton;
};

// A slider. The value lives in the control's bag as #slider_value
// (0..1, bound from the controller); SliderComponent positions the `slider_box_control` child along
// the track and clips the progress bars to the value.
struct SliderComponent {
    std::string name;                 // slider_name: the id the controller sees (onSlider)
    std::string boxControl = "slider_box";
    std::string progressControl = "slider_progress", progressHoverControl = "slider_progress_hover";
    std::string defaultControl = "slider_bar_default", hoverControl = "slider_bar_hover";
    int steps = 1;                    // slider_steps: >1 snaps to (steps-1) equal intervals
    bool vertical = false;            // slider_direction
};

// A toggle. Runtime state (`checked`) lives here and is mirrored
// into the bag as #toggle_state; a binding that targets #toggle_state drives it instead.
// A radio toggle unchecks the others sharing its toggle_name.
struct ToggleComponent {
    std::string name;                 // toggle_name (also the radio group key)
    bool radio = false;               // radio_toggle_group
    bool defaultState = false;        // toggle_default_state
    int forcedIndex = -1;             // toggle_group_forced_index (-1: the toggle's order in the group)
    int defaultSelected = 0;          // toggle_group_default_selected
    bool dropdown = false;            // a dropdown: checked = open; the next click elsewhere closes it
    std::string onButton, offButton;  // toggle_on_button / toggle_off_button
    std::string checkedControl, uncheckedControl, checkedHoverControl, uncheckedHoverControl;
    std::string checkedLockedControl, uncheckedLockedControl, checkedLockedHoverControl, uncheckedLockedHoverControl;
    bool checked = false;
    bool initialized = false;         // default state applied (needs the whole group, so first frame)
};

// ScrollViewComponent (scroll_view controls): which descendants are the clipping viewport, the
// moving content and the scrollbar, plus the runtime scroll position (px from the top).
struct ScrollViewComponent {
    std::string viewport = "scrolling_view_port", content = "scrolling_content";
    std::string box = "box", track = "track";
    float speed = 15.0f;  // scroll_speed: px per wheel notch step
    float offset = 0.0f;  // current scroll (px, 0 = top), clamped each frame
    float maxOffset = 0.0f;
};

// Focus — this control's node in the focus-navigation graph. The
// focus_change_* fields name a target by focus_identifier (resolved by the nav graph); v1 of the
// interaction layer navigates spatially and treats these as documented-but-unconsumed (follow-up).
struct FocusComponent {
    bool focusEnabled = false;
    std::string focusIdentifier;    // id that other controls' focus_change_* reference
    std::string focusChangeUp, focusChangeDown, focusChangeLeft, focusChangeRight;
    int defaultFocusPrecedence = 0;
    bool focusWrapEnabled = false;
    bool focusMagnetEnabled = false;
};

// A resolved pixel rectangle (top-left origin), filled by the layout solver.
struct LayoutRect {
    float x = 0, y = 0, w = 0, h = 0;
    bool solved = false;
};

// --- Control ----------------------------------------------------------------------------
// A property whose value names an animation instead of a value ("offset": "@common.header_icon_spring",
// the screen header's drop-in). The engine gives the control a UIAnimationComponent that plays it from
// the control's creation and follows its `next` chain. `uv`, `color` and `clip_ratio` animate the
// image's sprite (a `uv` flip_book is the loading spinners' frame cycle). An `anims` list's entries
// (the HUD chat line's wait-then-fade) write whatever their anim_type animates (Any); only the scoped
// tick plays them (a host may run its screens' `anims` transitions itself).
enum class AnimatedProperty : uint8_t { Offset, Size, Alpha, Uv, Color, ClipRatio, Any };
struct ParsedAnimLink; // animation.hpp
struct PropertyAnim {
    AnimatedProperty property = AnimatedProperty::Offset;
    std::string anim;         // the animation playing now (qualified, no '@')
    nlohmann::json inlineDef; // …or written in place ("alpha": {"anim_type": …}, the modal's fade-in)
    nlohmann::json scopedDef = nullptr; // …or `anim` as a scoped lookup resolved it (kept while that link plays)
    // The current link's definition, parsed the first time the link ticks; dropped whenever the link
    // changes (the chain moves on, a reset).
    std::shared_ptr<const ParsedAnimLink> parsed;
    float elapsed = 0.0f;     // seconds into it
    bool done = false;        // the chain has ended (its last value stays)
    bool started = false;     // an animation with a play_event has had it (or has none)
    // The control's own alpha before any animation wrote it: what scale_from_starting_alpha scales
    // (a screen's 0.7 dim fades in to 0.7, not to 1).
    float startAlpha = 1.0f;
    // A flip_book cycles until its control goes (unless `looping` is false): time into the current
    // frame, the frame, whether it plays backwards, and whether its single pass is over.
    struct FlipBook {
        float frameTime = 0.0f;
        int frame = 0;
        bool backwards = false;
        bool finished = false;
    };
    std::optional<FlipBook> flipBook; // set while a flip_book plays
    // The chain's first link, which the control's animation_reset_name event goes back to.
    std::string firstAnim;
    nlohmann::json firstInline;
    bool firstKept = false;
};

// texSize(name, &w, &h): a texture's pixel size for UV normalisation and nine-slice
// expansion. Return false for an unknown texture (then the quad spans the whole texture
// unsliced, and the renderer draws its missing-texture checker for a name that doesn't load).
// Supplied by the caller (the pack/atlas side).
using TexSizeFn = std::function<bool(const std::string&, float&, float&)>;

// A control's identity, stable while the control lives: it moves with the control (a child vector that
// grows or reorders keeps it) and a copy is a new control with a new identity (a template's clones, a
// copied tree). What a host holds across frames to find the same control again (UiInteraction's
// hovered / pressed / focused controls), where a pointer would dangle once the vector moved.
class ControlId {
public:
    ControlId() : mValue(next()) {}
    ControlId(const ControlId&) : mValue(next()) {}
    ControlId& operator=(const ControlId&) {
        mValue = next();
        return *this;
    }
    ControlId(ControlId&&) noexcept = default;
    ControlId& operator=(ControlId&&) noexcept = default;
    uint64_t value() const { return mValue; }

private:
    static uint64_t next();
    uint64_t mValue;
};

struct UIControl {
    ControlId id;
    std::string name;
    ControlType type = ControlType::Unknown;
    std::string typeName;

    ControlCommon common;
    LayoutComponent layout;
    std::vector<Binding> bindings;

    std::optional<SpriteComponent> sprite;
    std::optional<TextComponent> text;
    std::optional<StackPanelComponent> stack;
    std::optional<GridComponent> grid;
    std::optional<ButtonComponent> button;  // type == Button: state→child-control swap
    ButtonState buttonState = ButtonState::Default; // last applied (hover / pressed: animation controller properties)
    std::optional<InputComponent> input;    // button / input_panel: button_mappings + consume
    std::optional<FocusComponent> focus;    // focus-navigation node
    std::optional<EditBoxComponent> editBox;  // type == EditBox: text entry
    std::optional<ToggleComponent> toggle;  // type == Toggle: checked state + state-child swap
    std::optional<SliderComponent> slider;
    std::optional<ScrollViewComponent> scroll; // type == ScrollView: content offset + scrollbar  // type == Slider:
                                               // value → box position + progress clip
    std::string customRenderer; // type == Custom: the "renderer" name (vignette, …)
    std::vector<PropertyAnim> propertyAnims; // offset / size / alpha animated by a named anim

    nlohmann::json props; // full resolved property map (for later phases / unmodeled fields)
    LayoutRect rect; // solved geometry (.solved=false until layout runs)
    // Render-only scale of this control's subtree about `renderPivot` (a fraction of `rect`), from a
    // posed `.uianimation` channel (ui_anim_manager). Layout is unaffected — the engine applies the
    // channel transform when rendering, not to the solved rect.
    Vec2 renderScale{1.0f, 1.0f};
    Vec2 renderPivot{0.5f, 0.5f};
    Vec2 renderTranslate{0.0f, 0.0f}; // render-only translation (after the scale), UI units
    PropertyBag bag; // this control's property bag (binding targets written here)

    // Collection/grid items. A grid/factory is expanded into one instance of its item
    // template per collection entry; each instance root gets its index and the entry's data, and
    // `collection` bindings anywhere in the instance read from the nearest ancestor's collectionItem.
    int collectionIndex = -1; // >=0 on a grid-item instance root; -1 otherwise
    PropertyBag collectionItem; // the entry's "#name"->value data (set on the instance root)
    std::string factoryTemplate; // the template this instance was built from (per-entry factories)
    // Keyed factories (entries carrying "#factory_key": one item per message, as the HUD's chat): the
    // instance's key, so it outlives other entries coming and going; on the factory, the keys whose
    // item its animation destroyed (destroy_at_end), which aren't built again.
    int64_t factoryKey = -1;
    std::vector<int64_t> destroyedKeys;
    bool destroyPending = false; // an animation's destroy_at_end named this control: its parent drops it

    // Grids: the variable scope the item template resolves in (UIResolvedDef::scope).
    std::shared_ptr<const std::map<std::string, nlohmann::json>> templateScope;

    std::vector<UIControl> children;

    const UIControl* findChild(const std::string& n) const {
        for (const auto& c : children)
            if (c.name == n) return &c;
        return nullptr;
    }
};

} // namespace brera
