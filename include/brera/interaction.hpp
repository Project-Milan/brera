// JSON-UI interaction layer. Turns an abstract per-frame input (a panel-space pointer
// plus edge-triggered navigation) into hover / press / activate / focus against a laid-out
// UIControl tree, and writes the resulting button state back onto the tree (which of a button's
// default/hover/pressed/locked child controls is visible). It is the renderer- AND device-agnostic
// half of input: it never talks to SDL, a mouse, or OpenXR — a host converts whatever it has into a
// UiInputFrame:
//   • mouse  — cursor position → pointer.pos (panel pixels), left button → pointer.pressed;
//   • VR      — controller ray ∩ the UI panel plane → pointer.pos, trigger → pointer.pressed
//               (the floating-laser cursor), thumbstick/d-pad → nav.{up,down,left,right}.
// Because both collapse to the same UiInputFrame, the state machine below is identical for both;
// adding VR later is a host-side ray→plane projection, not a change here.
//
// Faithful to the engine's model: ButtonComponent swaps one of four named child
// controls by state; InputComponent carries button_mappings + consume_event; FocusComponent is the
// focus-navigation node. Hit-testing mirrors buildDrawList's geometry exactly (same pixel snap,
// accumulated `layer`, and clips_children scissor) so what you can click is what you can see on top.
#pragma once
#include "brera/base.hpp"
#include "brera/control.hpp"

#include <deque>
#include <optional>
#include <string>
#include <vector>

namespace brera {

// A device-agnostic pointer for one frame (mouse cursor now; VR laser→panel-plane hit later).
struct PointerInput {
    bool present = false;   // cursor is over the panel / the laser is hitting it this frame
    Vec2 pos{0, 0};         // panel-space position, in the same pixels as LayoutRect (top-left origin)
    bool pressed = false;   // primary button / trigger currently HELD (a level, not an edge)
    bool secondary = false; // the secondary button (right mouse) held: button.menu_secondary_select
    bool autoPlace = false; // a primary click is button.menu_auto_place (shift held)
    float wheel = 0.0f;     // scroll this frame, in wheel notches (+ = scroll content up / toward start)
};

// Edge-triggered navigation for one frame: each flag means "this nav input fired THIS frame"
// (the host detects the key/button down-edge). Drives focus movement for keyboard, gamepad and VR.
struct NavInput {
    bool up = false, down = false, left = false, right = false; // directional focus move
    bool activate = false;  // confirm / select (Enter, gamepad A, VR trigger-click on focus)
    bool back = false;      // cancel / back (Esc, gamepad B)
};

// Text typed this frame, for a focused edit box (the host's text-input events while one is focused).
struct TextInput {
    std::string typed;   // UTF-8 characters, in order
    int backspaces = 0;  // characters erased
    bool enter = false;  // Return
    bool cancel = false; // Escape: leave the box
};

struct UiInputFrame {
    PointerInput pointer;
    NavInput nav;
    // Raw buttons pressed this frame that act on the control under the pointer, by from_button_id
    // (button.menu_inventory_drop: a key over an inventory slot).
    std::vector<std::string> hoverButtons;
    TextInput text;
};

// A host's primary-button presses and releases from its event queue, delivered one per frame: a
// click whose press and release both fall between two frames (a trackpad tap, a slow frame) then
// still reads as a press frame followed by a release frame. Sampling only the live button state
// loses those clicks. Positions are in whatever space the host pushes.
class PointerButtonQueue {
public:
    void push(bool down, Vec2 pos);
    // This frame's button and position: the next undelivered press/release that changes `last` (the
    // previous frame's button), else `live` / `livePos`.
    bool next(bool last, bool live, Vec2 livePos, Vec2& pos);
    void clear() { mEdges.clear(); }

private:
    struct Edge {
        bool down;
        Vec2 pos;
    };
    std::deque<Edge> mEdges;
};

// An activation the UI produced this frame: a tap/click/confirm reached an interactive control.
struct UiAction {
    const UIControl* control = nullptr; // the activated control (valid until the tree is rebuilt)
    std::string controlName;            // its local name
    std::string buttonId;               // the logical to_button_id from button_mappings ("" if none)
    bool fromPointer = false;           // true: pointer click; false: focus activate (nav)
    // Control-name chain from the screen root down to `control` (inclusive). The interactive control
    // is usually a generic inner `button`; the distinguishing name (e.g. "store_button") is an
    // ancestor, so navigation routing matches against this whole path, not just controlName.
    std::vector<std::string> path;
    // The collection item the control belongs to (the nearest ancestor-or-self grid/factory instance
    // or collection_index-pinned child): its index and the container's collection_name. -1 / "" when
    // the control is not inside a collection. Lets a controller tell WHICH card/slot was tapped.
    int collectionIndex = -1;
    std::string collectionName;
    // Every enclosing collection index, outermost first (the last is collectionIndex): a sticker in a
    // journal category is {category, sticker}.
    std::vector<int> collectionPath;
    // A slider drag: the value the pointer sets, 0..1
    // (snapped to the slider's steps). `buttonId` is then the slider_name. Unset for a plain press.
    std::optional<float> sliderValue;
    // A toggle click: its new checked state and its index in its group (toggle_group_forced_index,
    // else the collection index, else its order among same-named toggles). `buttonId` is then the
    // toggle_name when the toggle maps no button id of its own.
    // An edit box's text changed (registerTextEditChangedEventHandler): `buttonId` is its text_box_name.
    std::optional<std::string> textValue;
    std::optional<bool> toggleState;
    int toggleIndex = -1;
    // Set when the screen controller consumed the action (its onButton returned true) — the host then
    // skips its own default for it (e.g. a close X that only shuts a popup inside the screen).
    bool handled = false;
    bool sounded = false; // the controller played its own sound for it (no generic click)
};

// Per-screen interaction state machine. One instance lives alongside a live screen; call setInput()
// with the host's frame, then update() after layout (rects solved) and before buildDrawList. Across
// frames it remembers controls by their ControlId and finds them again in the tree it is given, so a
// list that gains or loses entries while a press is held moves its rows without leaving it holding a
// stale control (a control that has gone is let go). Call reset() on a screen change.
class UiInteraction {
public:
    void setInput(const UiInputFrame& f) { mInput = f; }
    const UiInputFrame& input() const { return mInput; } // this frame's input (e.g. the cursor for look-at)

    // Optional viewport (panel pixels). When set (both > 0), focus navigation ignores focusable
    // controls whose centre is off-screen — the home screen keeps buttons in not-currently-shown
    // subscreens laid out off to the side, and spatial nav would otherwise jump to them. Pointer
    // hit-testing is unaffected (it is already bounded by what's under the cursor).
    void setViewport(Vec2 size) { mViewport = size; }

    // Advance one frame against the laid-out tree: hit-test the pointer, run hover/press/activate,
    // move focus on nav edges, then apply each button's state → child-control visibility. Mutates
    // `root` (visibility only). Returns the actions that fired this frame (pointer clicks + nav
    // activations). Safe to call with an all-default frame (then everything rests on its default).
    std::vector<UiAction> update(UIControl& root);

    // The UI events this frame's input raised (the scroll views' scrollbar.active when a scroll starts,
    // scrollbar.released when it ends — the touch scrollbar's fade), for the screen's animations.
    const std::vector<std::string>& events() const { return mEvents; }

    // An edit box has the keyboard: the host routes typed text to it (and not to its own keys).
    bool editing() const { return mEditing != nullptr; }
    // The last update moved a scroll view's offset (the wheel, a drag): its content is placed anew
    // by the next applyScrollOffsets.
    bool scrolled() const { return mScrolled; }
    // A held press is publishing its motion to a gesture-tracking control (into its bag).
    bool gesturing() const { return mGesture != nullptr; }
    // Nothing in motion: the last update raised no event, scrolled nothing, drove no gesture and no
    // wheel scroll is winding down. Another update with the same input on the same, unchanged tree
    // would then change nothing, so a host may skip it.
    bool quiet() const { return mWheelIdle < 0 && mEvents.empty() && !mScrolled && mGesture == nullptr; }
    // Give the keyboard to the edit box with this text_box_name (a controller opened its field).
    void focusEditBox(UIControl& root, const std::string& textBoxName);

    // Drop all transient state. Call on screen change (the held pointers would otherwise dangle).
    void reset();

    // Current state, for debug / a controller that wants to read it. Null when nothing applies. These
    // point into the tree the last update() saw: valid until that tree changes.
    const UIControl* hot() const { return mHot; }
    // The control under the pointer as a press on it would read (its collection slot), if any.
    std::optional<UiAction> describeHot(const UIControl& root) const;
    const UIControl* pressed() const { return mPressed; }
    const UIControl* focused() const { return mFocused; }

private:
    void updateToggles(UIControl& root, std::vector<UiAction>& actions, const UIControl* hot);
    void beginEdit(UIControl& box);
    void endEdit();
    void typeInto(UIControl& root, std::vector<UiAction>& actions);
    // Finds the remembered controls again in `root` by their ids: the pointers below are into this
    // tree from here on, null for a control no longer in it.
    void relocate(UIControl& root);
    // Remembers the pointers' controls by id, for the next relocate().
    void remember();

    enum Held { kHot, kPressed, kFocused, kDragScroll, kGesture, kPressedSecondary, kEditing, kHeldCount };
    uint64_t mHeldIds[kHeldCount] = {}; // the remembered controls' ids (0: none)

    UiInputFrame mInput;
    Vec2 mViewport{0, 0};                 // panel size for off-screen focus culling (0 = unbounded)
    const UIControl* mHot = nullptr;      // interactive control under the pointer this frame
    const UIControl* mPressed = nullptr;  // control the pointer went down on (armed for a click)
    const UIControl* mFocused = nullptr;  // control the nav focus rests on
    UIControl* mDragScroll = nullptr;     // scroll view being dragged (press moved past the slop)
    UIControl* mGesture = nullptr;        // gesture-tracking input panel the held press began on
    Vec2 mGestureLast{0, 0};              // pointer position at the last gesture update
    Vec2 mPressPos{0, 0};                 // where the current press started
    float mDragLastY = 0.0f;
    bool mPrevPressed = false;            // previous frame's pointer.pressed (press/release edges)
    const UIControl* mPressedSecondary = nullptr; // the secondary button's armed control
    bool mPrevSecondary = false;
    bool mPressAutoPlace = false;         // the primary press began with autoPlace
    std::vector<std::string> mEvents;     // this frame's UI events
    UIControl* mEditing = nullptr;        // the focused edit box
    int mWheelIdle = -1;                  // frames since the wheel last scrolled (-1: not scrolling)
    bool mScrolled = false;               // the last update moved a scroll offset
};

// Show each focused edit box's text in its text control (#item_name), with a blinking caret. Call after
// binding (the template binds the control to the screen's copy, a frame behind the typing).
void applyEditBoxes(UIControl& root, float dt);

// Offset every scroll view's content by its scroll position (ScrollViewComponent): after layout, the
// `scroll_content` subtree moves up by the offset inside its clipping `scroll_view_port`, the offset is
// clamped to [0, content − viewport], and the scrollbar `box` is placed along its `track`. Call after
// solveLayout and before interaction / the draw list (both then see the scrolled rects). A long grid
// in a scroll view builds only the entries near what shows: true when one now wants other entries
// than it has built, which the next collection expansion and layout give it.
bool applyScrollOffsets(UIControl& root);

// Centre every follows_cursor control (the inventory's held stack) on the pointer, its subtree with
// it. Call after layout. Hit-testing passes through such controls.
void applyFollowsCursor(UIControl& root, Vec2 pointer);

// Pose every slider from its bound #slider_value (0..1): the slider box's centre moves along the
// track from the start edge (value 0) to the end edge (value 1) — an offset of
// value·100% − size/2 on a centre-anchored box — and the progress bars are clipped to the value
// (their clip ratio is 1 - value). Call after binding, before layout.
void applySliderStates(UIControl& root);

// Show each toggle's state child for its checked state (its default, or its bound #toggle_state) — as
// the interaction does each frame, but before layout, so a "%c" size counts the one state shown, not
// all eight. Call after binding, before layout.
void applyToggleStates(UIControl& root);

// --- Exposed for testing / reuse --------------------------------------------------------
// The interactive control under `pos` (panel pixels): the top-most (highest accumulated `layer`,
// then latest in document order) visible control carrying an InputComponent whose pixel-snapped rect
// contains the point and is not clipped away. Null if the point hits no interactive control. This is
// the same visibility/layer/clip logic buildDrawList uses, so hit-testing agrees with what's drawn.
const UIControl* hitTest(const UIControl& root, Vec2 pos);

// Compute a button's current visual state from live interaction state (used by update(); exposed so
// the rule is testable in isolation). `enabled` is the control's resolved `#enabled`.
ButtonState buttonStateFor(const UIControl& button, bool enabled, const UIControl* hot, const UIControl* pressed,
                           const UIControl* focused, bool pointerPresent);

} // namespace brera
