#include "brera/interaction.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>

namespace brera {

uint64_t ControlId::next() {
    static std::atomic<uint64_t> counter{0};
    return counter.fetch_add(1, std::memory_order_relaxed) + 1; // (0 is "none")
}

namespace {

constexpr int kHeldSlots = 7;

void findHeld(UIControl& c, const uint64_t (&ids)[kHeldSlots], UIControl* (&out)[kHeldSlots], int& left) {
    for (int i = 0; i < kHeldSlots; ++i)
        if (ids[i] != 0 && ids[i] == c.id.value() && !out[i]) {
            out[i] = &c;
            --left;
        }
    for (UIControl& ch : c.children) {
        if (left <= 0) return;
        findHeld(ch, ids, out, left);
    }
}

const UIControl* findById(const UIControl& c, uint64_t id) {
    if (c.id.value() == id) return &c;
    for (const UIControl& ch : c.children)
        if (const UIControl* f = findById(ch, id)) return f;
    return nullptr;
}

} // namespace

void UiInteraction::relocate(UIControl& root) {
    static_assert(kHeldCount == kHeldSlots);
    UIControl* found[kHeldSlots] = {};
    int left = 0;
    for (uint64_t id : mHeldIds) left += id != 0;
    if (left > 0) findHeld(root, mHeldIds, found, left);
    mHot = found[kHot];
    mPressed = found[kPressed];
    mFocused = found[kFocused];
    mDragScroll = found[kDragScroll];
    mGesture = found[kGesture];
    mPressedSecondary = found[kPressedSecondary];
    mEditing = found[kEditing];
}

void UiInteraction::remember() {
    const UIControl* held[kHeldSlots] = {mHot, mPressed, mFocused, mDragScroll, mGesture, mPressedSecondary, mEditing};
    for (int i = 0; i < kHeldSlots; ++i) mHeldIds[i] = held[i] ? held[i]->id.value() : 0;
}

namespace {

// Pixel-snap and clip-intersect exactly as draw.cpp does, so hit-testing lines up with what is
// drawn (top-left floored, bottom-right ceiled; an unsolved clip means "no clip yet").
LayoutRect snapRect(const LayoutRect& r) {
    float x0 = std::floor(r.x), y0 = std::floor(r.y);
    float x1 = std::ceil(r.x + r.w), y1 = std::ceil(r.y + r.h);
    return {x0, y0, x1 - x0, y1 - y0, true};
}
LayoutRect clipIntersect(const LayoutRect& a, const LayoutRect& b) {
    if (!a.solved) return b;
    float x0 = std::max(a.x, b.x), y0 = std::max(a.y, b.y);
    float x1 = std::min(a.x + a.w, b.x + b.w), y1 = std::min(a.y + a.h, b.y + b.h);
    if (x1 < x0) x1 = x0;
    if (y1 < y0) y1 = y0;
    return {x0, y0, x1 - x0, y1 - y0, true};
}
bool contains(const LayoutRect& r, Vec2 p) { return p.x >= r.x && p.x < r.x + r.w && p.y >= r.y && p.y < r.y + r.h; }

// A control answers input when it carries an InputComponent (buttons always do; input_panels with
// button_mappings / cancel_all_input do). Matches the engine's "has an InputComponent" test.
bool isInteractive(const UIControl& c) { return c.input.has_value(); }

Vec2 rectCenter(const LayoutRect& r) { return {r.x + r.w * 0.5f, r.y + r.h * 0.5f}; }

// --- Hit-test walk ----------------------------------------------------------------------
struct HitAcc {
    Vec2 pos;
    const UIControl* best = nullptr;
    int bestLayer = 0;
    long bestOrder = -1;  // DFS visitation index; later (larger) wins at an equal layer
    long order = 0;
};

void hitWalk(const UIControl& c, int parentLayer, const LayoutRect& clip, HitAcc& acc) {
    if (!c.common.visible) return;
    if (c.layout.followsCursor) return; // it rides the pointer: what lies under it takes the clicks
    int selfLayer = parentLayer + c.common.layer;
    long myOrder = acc.order++;

    if (c.rect.solved) {
        LayoutRect r = snapRect(c.rect);
        bool inside = contains(r, acc.pos) && (!clip.solved || contains(clip, acc.pos));
        if (inside && isInteractive(c) &&
            (acc.best == nullptr || selfLayer > acc.bestLayer ||
             (selfLayer == acc.bestLayer && myOrder > acc.bestOrder))) {
            acc.best = &c;
            acc.bestLayer = selfLayer;
            acc.bestOrder = myOrder;
        }
    }

    LayoutRect childClip = clip;
    if (c.common.clipsChildren && c.rect.solved) childClip = clipIntersect(clip, snapRect(c.rect));
    for (const auto& ch : c.children) hitWalk(ch, selfLayer, childClip, acc);
}

// --- Focus traversal --------------------------------------------------------------------
// A control is focusable when it is a button or explicitly focus_enabled. Collected with their
// snapped centre for spatial navigation.
struct Focusable {
    const UIControl* control;
    Vec2 center;
    int precedence;
};
bool isFocusable(const UIControl& c) {
    if (!c.common.visible || !c.common.enabled || !c.rect.solved) return false;
    if (c.button) return true;
    return c.focus && c.focus->focusEnabled;
}
void collectFocusables(const UIControl& c, std::vector<Focusable>& out) {
    if (!c.common.visible) return;
    if (isFocusable(c))
        out.push_back({&c, rectCenter(snapRect(c.rect)), c.focus ? c.focus->defaultFocusPrecedence : 0});
    for (const auto& ch : c.children) collectFocusables(ch, out);
}

// Nearest focusable whose centre lies in direction (dx,dy) from `from`. Distance weights the
// cross-axis so a near-straight move is preferred (the engine's focus "magnet" behaviour, simplified
// to a projection score). Returns null if none lie that way.
const UIControl* nearestInDir(const std::vector<Focusable>& fs, const UIControl* from, int dx, int dy) {
    Vec2 origin{0, 0};
    for (const auto& f : fs)
        if (f.control == from) origin = f.center;

    const UIControl* best = nullptr;
    float bestScore = std::numeric_limits<float>::max();
    for (const auto& f : fs) {
        if (f.control == from) continue;
        float along = (f.center.x - origin.x) * dx + (f.center.y - origin.y) * dy;
        if (along <= 0.5f) continue; // must make real progress in the requested direction
        float cross = std::abs((f.center.x - origin.x) * dy + (f.center.y - origin.y) * dx);
        float score = along + cross * 3.0f; // penalise lateral drift so straight moves win
        if (score < bestScore) {
            bestScore = score;
            best = f.control;
        }
    }
    return best;
}

// The first focus target when nothing is focused yet: highest precedence, then earliest in order.
const UIControl* firstFocus(const std::vector<Focusable>& fs) {
    const UIControl* best = nullptr;
    int bestPrec = std::numeric_limits<int>::min();
    for (const auto& f : fs)
        if (f.precedence > bestPrec) {
            bestPrec = f.precedence;
            best = f.control;
        }
    return best;
}

// The logical action id a control activates to for a raw button: the "pressed" mapping from that
// button. A primary press (button.menu_select) that no mapping names falls back to the control's
// first "pressed" mapping (or its first mapping) → to_button_id. Empty when the control carries no
// mapping or an empty target.
std::string actionId(const UIControl& c, const std::string& from = "button.menu_select") {
    if (!c.input) return {};
    const InputComponent& in = *c.input;
    for (const auto& m : in.buttonMappings)
        if (m.fromButtonId == from && m.mappingType == "pressed" && !m.toButtonId.empty()) return m.toButtonId;
    if (from != "button.menu_select") return {};
    for (const auto& m : in.buttonMappings)
        if (m.mappingType == "pressed" && !m.toButtonId.empty()) return m.toButtonId;
    for (const auto& m : in.buttonMappings)
        if (!m.toButtonId.empty()) return m.toButtonId;
    return {};
}

// The control chain from `root` down to `target` (inclusive), or empty if not found.
bool pathToRec(const UIControl& c, const UIControl* target, std::vector<const UIControl*>& out) {
    out.push_back(&c);
    if (&c == target) return true;
    for (const auto& ch : c.children)
        if (pathToRec(ch, target, out)) return true;
    out.pop_back();
    return false;
}

// The collection a container displays (grid / factory / indexed children), "" if none.
std::string containerCollection(const UIControl& c) {
    if (c.grid && !c.grid->collectionName.empty()) return c.grid->collectionName;
    if (c.props.is_object()) {
        auto it = c.props.find("collection_name");
        if (it != c.props.end() && it->is_string()) return it->get<std::string>();
    }
    return {};
}

UiAction makeAction(const UIControl& root, const UIControl& c, bool fromPointer,
                    const std::string& from = "button.menu_select") {
    UiAction a{.control = &c, .controlName = c.name, .buttonId = actionId(c, from), .fromPointer = fromPointer};
    std::vector<const UIControl*> chain;
    pathToRec(root, &c, chain);
    a.path.reserve(chain.size());
    for (const UIControl* n : chain) a.path.push_back(n->name);
    for (const UIControl* n : chain)
        if (n->collectionIndex >= 0) a.collectionPath.push_back(n->collectionIndex);
    // The nearest collection item above the control: which card / slot / recipe was tapped.
    for (size_t i = chain.size(); i-- > 0;)
        if (chain[i]->collectionIndex >= 0) {
            a.collectionIndex = chain[i]->collectionIndex;
            if (i > 0) a.collectionName = containerCollection(*chain[i - 1]);
            break;
        }
    return a;
}

// --- Button-state application -----------------------------------------------------------
// Show the child control that matches `state`, hide the other three named state children. Children
// not among the four names (the button's shared background/number badge) are left untouched.
void applyButtonState(UIControl& button, ButtonState state) {
    button.buttonState = state;
    const ButtonComponent& b = *button.button;
    const std::string* show = &b.defaultControl; // ButtonState::Default
    switch (state) {
    case ButtonState::Default: break;
    case ButtonState::Hover: show = &b.hoverControl; break;
    case ButtonState::Pressed: show = &b.pressedControl; break;
    case ButtonState::Locked: show = &b.lockedControl; break;
    }
    for (UIControl& ch : button.children) {
        bool isState = ch.name == b.defaultControl || ch.name == b.hoverControl || ch.name == b.pressedControl ||
                       ch.name == b.lockedControl;
        if (isState) ch.common.visible = (ch.name == *show);
    }
}

void applyStatesWalk(UIControl& c, const UIControl* hot, const UIControl* pressed, const UIControl* focused,
                     bool pointerPresent) {
    if (c.button) applyButtonState(c, buttonStateFor(c, c.common.enabled, hot, pressed, focused, pointerPresent));
    for (auto& ch : c.children) applyStatesWalk(ch, hot, pressed, focused, pointerPresent);
}

} // namespace

const UIControl* hitTest(const UIControl& root, Vec2 pos) {
    HitAcc acc;
    acc.pos = pos;
    LayoutRect noClip; // solved == false
    hitWalk(root, 0, noClip, acc);
    return acc.best;
}

ButtonState buttonStateFor(const UIControl& button, bool enabled, const UIControl* hot, const UIControl* pressed,
                           const UIControl* focused, bool pointerPresent) {
    const UIControl* self = &button;
    if (!enabled) return ButtonState::Locked;
    if (pressed == self && hot == self) return ButtonState::Pressed;     // held down over itself
    if ((pointerPresent && hot == self) || focused == self) return ButtonState::Hover;
    // A selected edit box holds the focus: it shows its hover state
    // while typed into (the chat box's edit_box_indent_hover outline).
    if (button.editBox && button.editBox->focused) return ButtonState::Hover;
    return ButtonState::Default;
}

namespace {

// The bottom edge of everything visible under `c` (its own rect included): the real extent of a
// scroll content whose authored size undercounts it (the recipe list is "100%c - 250px").
float visibleBottom(const UIControl& c) {
    float b = c.rect.solved ? c.rect.y + c.rect.h : 0.0f;
    for (const UIControl& ch : c.children)
        if (ch.common.visible) b = std::max(b, visibleBottom(ch));
    return b;
}

void shiftSubtree(UIControl& c, float dy) {
    if (c.rect.solved) c.rect.y += dy;
    for (UIControl& ch : c.children) shiftSubtree(ch, dy);
}
void shiftSubtreeXY(UIControl& c, float dx, float dy) {
    if (c.rect.solved) {
        c.rect.x += dx;
        c.rect.y += dy;
    }
    for (UIControl& ch : c.children) shiftSubtreeXY(ch, dx, dy);
}

// The mutable node of the tree for a const pointer into it (hit-testing hands back const pointers).
UIControl* findMutable(UIControl& c, const UIControl* target) {
    if (&c == target) return &c;
    for (UIControl& ch : c.children)
        if (UIControl* f = findMutable(ch, target)) return f;
    return nullptr;
}

// The deepest visible scroll view whose rect holds `pos` (rects already scrolled).
UIControl* scrollViewAt(UIControl& c, Vec2 pos) {
    if (!c.common.visible) return nullptr;
    for (auto it = c.children.rbegin(); it != c.children.rend(); ++it)
        if (UIControl* f = scrollViewAt(*it, pos)) return f;
    if (c.scroll && c.rect.solved && pos.x >= c.rect.x && pos.x < c.rect.x + c.rect.w && pos.y >= c.rect.y &&
        pos.y < c.rect.y + c.rect.h && c.scroll->maxOffset > 0.0f)
        return &c;
    return nullptr;
}

} // namespace

void PointerButtonQueue::push(bool down, Vec2 pos) {
    if (mEdges.size() < 16) mEdges.push_back({down, pos}); // a stalled frame can't build an endless backlog
}

bool PointerButtonQueue::next(bool last, bool live, Vec2 livePos, Vec2& pos) {
    // Edges that don't change the delivered state are spent (e.g. a release whose press the live
    // state already delivered).
    while (!mEdges.empty() && mEdges.front().down == last) mEdges.pop_front();
    if (mEdges.empty()) {
        pos = livePos;
        return live;
    }
    const Edge e = mEdges.front();
    mEdges.pop_front();
    pos = e.pos;
    return e.down;
}

namespace {

UIControl* findNamedDescendant(UIControl& c, const std::string& name) {
    for (UIControl& ch : c.children) {
        if (ch.name == name) return &ch;
        if (UIControl* f = findNamedDescendant(ch, name)) return f;
    }
    return nullptr;
}

// UTF-8: the byte length of the character starting with `lead`.
size_t utf8Len(unsigned char lead) { return lead < 0x80 ? 1 : (lead >> 5) == 6 ? 2 : (lead >> 4) == 14 ? 3 : 4; }

size_t utf8Count(const std::string& s) {
    size_t n = 0;
    for (size_t i = 0; i < s.size(); i += utf8Len(static_cast<unsigned char>(s[i]))) ++n;
    return n;
}

} // namespace

void UiInteraction::beginEdit(UIControl& box) {
    if (mEditing) endEdit();
    mEditing = &box;
    EditBoxComponent& e = *box.editBox;
    e.focused = true;
    e.caretTime = 0.0f;
    e.text.clear(); // from what the box shows (its text control's bound #item_name)
    if (UIControl* t = findNamedDescendant(box, e.textControl))
        if (const PropertyBag::Value* v = t->bag.get("#item_name"); v && v->is_string()) e.text = v->get<std::string>();
}

namespace {

UIControl* findEditBox(UIControl& c, const std::string& name) {
    if (c.editBox && c.editBox->textBoxName == name) return &c;
    for (UIControl& k : c.children)
        if (UIControl* f = findEditBox(k, name)) return f;
    return nullptr;
}

} // namespace

void UiInteraction::focusEditBox(UIControl& root, const std::string& textBoxName) {
    relocate(root);
    if (UIControl* box = findEditBox(root, textBoxName)) beginEdit(*box);
    remember();
}

void UiInteraction::endEdit() {
    if (mEditing && mEditing->editBox) mEditing->editBox->focused = false;
    mEditing = nullptr;
}

// The frame's typing into the focused box: characters its text_type takes, up to max_length; each
// change is a text-changed event. Enter leaves a single-line box (breaks a multiline one's line), as
// does Escape.
void UiInteraction::typeInto(UIControl& root, std::vector<UiAction>& actions) {
    EditBoxComponent& e = *mEditing->editBox;
    const TextInput& in = mInput.text;
    bool changed = false;
    for (int i = 0; i < in.backspaces && !e.text.empty(); ++i) {
        size_t at = e.text.size() - 1;
        while (at > 0 && (static_cast<unsigned char>(e.text[at]) & 0xC0) == 0x80) --at;
        e.text.erase(at);
        changed = true;
    }
    std::string typed = in.typed;
    if (in.enter && e.multiline) typed += "\n";
    for (size_t i = 0; i < typed.size();) {
        const size_t n = std::min(utf8Len(static_cast<unsigned char>(typed[i])), typed.size() - i);
        const std::string ch = typed.substr(i, n);
        i += n;
        const unsigned char c0 = static_cast<unsigned char>(ch[0]);
        if (c0 < 0x20 && ch != "\n") continue; // control characters
        if (e.textType == "NumberChars" && !(c0 >= '0' && c0 <= '9')) continue;
        if (e.maxLength > 0 && static_cast<int>(utf8Count(e.text)) >= e.maxLength) break;
        e.text += ch;
        changed = true;
    }
    if (changed) {
        e.caretTime = 0.0f;
        UiAction a = makeAction(root, *mEditing, /*fromPointer=*/false);
        a.buttonId = e.textBoxName;
        a.textValue = e.text;
        actions.push_back(std::move(a));
    }
    if (in.cancel || (in.enter && !e.multiline)) endEdit();
}

void applyEditBoxes(UIControl& c, float dt) {
    if (c.editBox && c.editBox->focused) {
        EditBoxComponent& e = *c.editBox;
        e.caretTime += dt;
        const bool caret = std::fmod(e.caretTime, 1.0f) < 0.5f; // the caret blinks once a second
        if (UIControl* t = findNamedDescendant(c, e.textControl)) t->bag.set("#item_name", e.text + (caret ? "_" : ""));
    }
    for (UIControl& k : c.children) applyEditBoxes(k, dt);
}

void UiInteraction::reset() {
    mDragScroll = mGesture = nullptr;
    mHot = mPressed = mFocused = mPressedSecondary = nullptr;
    for (uint64_t& id : mHeldIds) id = 0;
    mScrolled = false;
    mPrevPressed = mPrevSecondary = false;
    mEvents.clear();
    mWheelIdle = -1;
    mEditing = nullptr;
}

namespace {

void collectToggles(UIControl& c, std::vector<UIControl*>& out) {
    if (c.toggle) out.push_back(&c);
    for (UIControl& ch : c.children) collectToggles(ch, out);
}

bool bindsToggleState(const UIControl& c) {
    for (const Binding& b : c.bindings)
        if (b.bindingNameOverride == "#toggle_state" || b.targetPropertyName == "#toggle_state" ||
            (b.bindingNameOverride.empty() && b.bindingName == "#toggle_state"))
            return true;
    return false;
}

// A toggle's index in its group: the forced index, else its collection index (a toggle grid), else
// its order among the toggles sharing its name.
int toggleIndexOf(const UIControl& t, const std::vector<UIControl*>& all) {
    if (t.toggle->forcedIndex >= 0) return t.toggle->forcedIndex;
    if (t.collectionIndex >= 0) return t.collectionIndex;
    int i = 0;
    for (const UIControl* o : all) {
        if (o == &t) return i;
        if (o->toggle->name == t.toggle->name) ++i;
    }
    return -1;
}

void setToggleChecked(UIControl& t, bool on, const std::vector<UIControl*>& all) {
    t.toggle->checked = on;
    if (on && t.toggle->radio) // the rest of the group unchecks
        for (UIControl* o : all)
            if (o != &t && o->toggle->radio && o->toggle->name == t.toggle->name) o->toggle->checked = false;
}

void showToggleState(UIControl& t, bool hot) {
    const ToggleComponent& tg = *t.toggle;
    const bool locked = !t.common.enabled;
    const std::string& want = tg.checked ? (locked ? (hot ? tg.checkedLockedHoverControl : tg.checkedLockedControl)
                                                   : (hot ? tg.checkedHoverControl : tg.checkedControl))
                                         : (locked ? (hot ? tg.uncheckedLockedHoverControl : tg.uncheckedLockedControl)
                                                   : (hot ? tg.uncheckedHoverControl : tg.uncheckedControl));
    // Fall back to the plain checked/unchecked child when a hover/locked variant is not authored.
    const std::string& plain = tg.checked ? tg.checkedControl : tg.uncheckedControl;
    const std::string* show = &want;
    bool found = false;
    for (const UIControl& ch : t.children) found = found || (!want.empty() && ch.name == want);
    if (!found) show = &plain;
    const std::string* states[] = {&tg.checkedControl,
                                   &tg.uncheckedControl,
                                   &tg.checkedHoverControl,
                                   &tg.uncheckedHoverControl,
                                   &tg.checkedLockedControl,
                                   &tg.uncheckedLockedControl,
                                   &tg.checkedLockedHoverControl,
                                   &tg.uncheckedLockedHoverControl};
    for (UIControl& ch : t.children) {
        bool isState = false;
        for (const std::string* n : states) isState = isState || (!n->empty() && ch.name == *n);
        if (isState) ch.common.visible = (ch.name == *show);
    }
}

} // namespace

namespace {

// Initial state: toggle_default_state, or for a radio group the default-selected index; then a bound
// #toggle_state (written by this frame's binding pass) drives the checked state.
void settleToggles(const std::vector<UIControl*>& all) {
    for (UIControl* t : all)
        if (!t->toggle->initialized) {
            t->toggle->checked = t->toggle->dropdown ? false // (a dropdown starts closed)
                                 : t->toggle->radio  ? toggleIndexOf(*t, all) == t->toggle->defaultSelected
                                                     : t->toggle->defaultState;
            t->toggle->initialized = true;
        }
    for (UIControl* t : all)
        if (bindsToggleState(*t))
            if (const PropertyBag::Value* v = t->bag.get("#toggle_state"); v && v->is_boolean())
                t->toggle->checked = v->get<bool>();
}

} // namespace

void applyToggleStates(UIControl& root) {
    std::vector<UIControl*> all;
    collectToggles(root, all);
    settleToggles(all);
    for (UIControl* t : all) showToggleState(*t, false);
}

void UiInteraction::updateToggles(UIControl& root, std::vector<UiAction>& actions, const UIControl* hot) {
    std::vector<UIControl*> all;
    collectToggles(root, all);
    if (all.empty()) return;
    settleToggles(all);

    // Clicks: toggle_on_button checks; toggle_off_button
    // unchecks (a radio toggle stays checked); any other press flips a plain toggle and checks a
    // radio one.
    for (UiAction& a : actions) {
        UIControl* t = nullptr;
        for (UIControl* c : all)
            if (c == a.control) t = c;
        if (!t || !t->common.enabled) continue;
        const ToggleComponent& tg = *t->toggle;
        bool on = tg.radio ? true : !tg.checked;
        if (!tg.onButton.empty() && a.buttonId == tg.onButton) on = true;
        else if (!tg.offButton.empty() && a.buttonId == tg.offButton) on = tg.radio;
        setToggleChecked(*t, on, all);
        a.toggleState = on;
        a.toggleIndex = toggleIndexOf(*t, all);
        if (a.buttonId.empty() || a.buttonId == "button.menu_select") a.buttonId = tg.name; // generic click id
    }

    // An open dropdown closes on a click anywhere else (its content maps every select to
    // button.dropdown_exit): picking one of its options, or a click outside it.
    for (UIControl* t : all) {
        if (!t->toggle->dropdown || !t->toggle->checked) continue;
        bool own = false, other = false;
        for (const UiAction& a : actions) (a.control == t ? own : other) = true;
        if (other && !own) t->toggle->checked = false;
    }

    for (UIControl* t : all) {
        t->bag.set("#toggle_state", t->toggle->checked);
        showToggleState(*t, t == hot);
    }
}

std::vector<UiAction> UiInteraction::update(UIControl& root) {
    std::vector<UiAction> actions;
    relocate(root); // the controls held from earlier frames, wherever they are in this tree now
    // (remembered by id again on the way out, whichever way that is)
    struct RememberOnExit {
        UiInteraction& self;
        ~RememberOnExit() { self.remember(); }
    } rememberOnExit{*this};

    // 1) Pointer hover + press/release → click.
    mHot = mInput.pointer.present ? hitTest(root, mInput.pointer.pos) : nullptr;
    bool down = mInput.pointer.present && mInput.pointer.pressed;

    // Scrolling: the wheel scrolls the scroll view under the pointer; a press that drags vertically
    // past a small slop scrolls it like a touch drag and cancels the pending click.
    mEvents.clear();
    mScrolled = false;
    UIControl* const wasDragging = mDragScroll;
    bool wheeled = false;
    if (mInput.pointer.present && mInput.pointer.wheel != 0.0f)
        if (UIControl* sv = scrollViewAt(root, mInput.pointer.pos)) {
            sv->scroll->offset -= mInput.pointer.wheel * sv->scroll->speed * 3.0f;
            wheeled = mScrolled = true;
        }
    // A wheel scroll is active while it turns and released a few frames after it stops.
    if (wheeled) {
        if (mWheelIdle < 0) mEvents.push_back("scrollbar.active");
        mWheelIdle = 0;
    } else if (mWheelIdle >= 0 && ++mWheelIdle > 10) {
        mWheelIdle = -1;
        mEvents.push_back("scrollbar.released");
    }
    if (down && !mPrevPressed) {
        mPressPos = mInput.pointer.pos;
        mDragLastY = mInput.pointer.pos.y;
        mDragScroll = nullptr;
    }
    if (down && mPrevPressed && !mDragScroll && std::abs(mInput.pointer.pos.y - mPressPos.y) > 8.0f &&
        !(mPressed && mPressed->slider))
        if ((mDragScroll = scrollViewAt(root, mPressPos))) {
            mPressed = nullptr; // a drag is a scroll, not a click
            mDragLastY = mPressPos.y;
        }
    if (down && mDragScroll) {
        if (mInput.pointer.pos.y != mDragLastY) mScrolled = true;
        mDragScroll->scroll->offset -= mInput.pointer.pos.y - mDragLastY;
        mDragLastY = mInput.pointer.pos.y;
    }
    if (!down) mDragScroll = nullptr;
    if (mDragScroll && !wasDragging) mEvents.push_back("scrollbar.active"); // a drag scroll starts…
    if (!mDragScroll && wasDragging) mEvents.push_back("scrollbar.released"); // …and ends

    // Gesture tracking: a press on a gesture-tracking input panel publishes
    // the pointer's motion each frame (source 3, delta in logical px; 0 while held still) until the
    // release, which writes source 1 and zero deltas. A drag that turns into a scroll ends it.
    auto endGesture = [&]() {
        if (!mGesture) return;
        mGesture->bag.set("#gesture_delta_source", 1);
        mGesture->bag.set("#gesture_mouse_delta_x", 0.0f);
        mGesture->bag.set("#gesture_mouse_delta_y", 0.0f);
        mGesture = nullptr;
    };
    if (down && !mPrevPressed && mHot && mHot->input && !mHot->input->gestureTrackingButton.empty()) {
        mGesture = findMutable(root, mHot);
        mGestureLast = mInput.pointer.pos;
    }
    if (mGesture && (!down || mDragScroll)) endGesture();
    if (mGesture) {
        mGesture->bag.set("#gesture_delta_source", 3);
        mGesture->bag.set("#gesture_mouse_delta_x", mInput.pointer.pos.x - mGestureLast.x);
        mGesture->bag.set("#gesture_mouse_delta_y", mInput.pointer.pos.y - mGestureLast.y);
        mGestureLast = mInput.pointer.pos;
    }

    // Text entry: a press off the focused edit box lets it go (and still reaches
    // what it landed on); a click on an edit box takes the keyboard.
    if (down && !mPrevPressed && mEditing && mHot != mEditing) endEdit();
    if (down && !mPrevPressed) {
        mPressed = mHot;                 // arm: remember what the press landed on
        mPressAutoPlace = mInput.pointer.autoPlace;
    } else if (!down && mPrevPressed) {  // release
        if (mPressed && mPressed == mHot && mPressed->common.enabled) {
            UiAction a = makeAction(root, *mPressed, /*fromPointer=*/true,
                                    mPressAutoPlace ? "button.menu_auto_place" : "button.menu_select");
            // A control without an auto-place mapping takes a shift click as a plain one.
            if (mPressAutoPlace && a.buttonId.empty()) a.buttonId = actionId(*mPressed);
            actions.push_back(std::move(a));
            if (mPressed->editBox && mEditing != mPressed) beginEdit(*const_cast<UIControl*>(mPressed));
        }
        mPressed = nullptr;
    }
    mPrevPressed = down;
    if (mEditing) typeInto(root, actions);

    // The secondary button: a click on what maps button.menu_secondary_select (nothing else).
    const bool down2 = mInput.pointer.present && mInput.pointer.secondary;
    if (down2 && !mPrevSecondary) {
        mPressedSecondary = mHot;
    } else if (!down2 && mPrevSecondary) {
        if (mPressedSecondary && mPressedSecondary == mHot && mPressedSecondary->common.enabled) {
            UiAction a = makeAction(root, *mPressedSecondary, /*fromPointer=*/true, "button.menu_secondary_select");
            if (!a.buttonId.empty()) actions.push_back(std::move(a));
        }
        mPressedSecondary = nullptr;
    }
    mPrevSecondary = down2;

    // Keys aimed at the hovered control (its mapping from that button).
    if (mHot && mHot->common.enabled)
        for (const std::string& b : mInput.hoverButtons) {
            UiAction a = makeAction(root, *mHot, /*fromPointer=*/true, b);
            if (!a.buttonId.empty()) actions.push_back(std::move(a));
        }

    // Slider drag: while the press that landed on a slider is held, the pointer sets its value
    // (the pointer's offset along the track over the
    // track length, clamped, snapped to the steps). Emitted only when the value changes.
    if (down && mPressed && mPressed->slider && mPressed->common.enabled && mPressed->rect.solved) {
        const SliderComponent& sl = *mPressed->slider;
        const LayoutRect& r = mPressed->rect;
        float v = sl.vertical ? (r.h > 0 ? (mInput.pointer.pos.y - r.y) / r.h : 0.0f)
                              : (r.w > 0 ? (mInput.pointer.pos.x - r.x) / r.w : 0.0f);
        v = std::clamp(v, 0.0f, 1.0f);
        if (sl.steps > 1)
            v = std::floor(static_cast<float>(sl.steps - 1) * v + 0.5f) / static_cast<float>(sl.steps - 1);
        const PropertyBag::Value* cur = mPressed->bag.get("#slider_value");
        if (!cur || !cur->is_number() || std::abs(cur->get<float>() - v) > 1e-4f) {
            UiAction a = makeAction(root, *mPressed, /*fromPointer=*/true);
            a.buttonId = sl.name;
            a.sliderValue = v;
            actions.push_back(std::move(a));
        }
    }

    // A pointer press also moves focus to what it pressed (so nav + pointer share one focus).
    if (down && mHot && (mHot->button || (mHot->focus && mHot->focus->focusEnabled))) mFocused = mHot;

    // 2) Nav: directional focus move + activate. Flags are host-detected edges (fire once).
    const NavInput& nav = mInput.nav;
    if (nav.up || nav.down || nav.left || nav.right || nav.activate) {
        std::vector<Focusable> fs;
        collectFocusables(root, fs);
        // Cull focusables whose centre is off the viewport (buttons parked in other subscreens).
        if (mViewport.x > 0 && mViewport.y > 0) {
            std::vector<Focusable> on;
            on.reserve(fs.size());
            for (const auto& f : fs)
                if (f.center.x >= 0 && f.center.x < mViewport.x && f.center.y >= 0 && f.center.y < mViewport.y)
                    on.push_back(f);
            fs.swap(on);
        }
        // Drop a stale focus that is no longer focusable (hidden/removed this frame).
        bool focusValid = false;
        for (const auto& f : fs)
            if (f.control == mFocused) focusValid = true;
        if (!focusValid) mFocused = nullptr;

        if (nav.up || nav.down || nav.left || nav.right) {
            int dx = (nav.right ? 1 : 0) - (nav.left ? 1 : 0);
            int dy = (nav.down ? 1 : 0) - (nav.up ? 1 : 0);
            if (!mFocused) {
                mFocused = firstFocus(fs);
            } else if (const UIControl* next = nearestInDir(fs, mFocused, dx, dy)) {
                mFocused = next;
            }
        }
        if (nav.activate && mFocused && mFocused->common.enabled)
            actions.push_back(makeAction(root, *mFocused, /*fromPointer=*/false));
    }

    // 3) Toggles: sync bound states, apply this frame's clicks (radio groups), show the state child.
    updateToggles(root, actions, mHot);

    // 4) Write button states back onto the tree for this frame's draw list.
    applyStatesWalk(root, mHot, mPressed, mFocused, mInput.pointer.present);
    return actions;
}

namespace {

UIControl* findDescendant(UIControl& c, const std::string& name) {
    for (UIControl& ch : c.children) {
        if (ch.name == name) return &ch;
        if (UIControl* f = findDescendant(ch, name)) return f;
    }
    return nullptr;
}

void poseSlider(UIControl& c) {
    const SliderComponent& sl = *c.slider;
    float v = 0.0f;
    if (const PropertyBag::Value* val = c.bag.get("#slider_value"); val && val->is_number())
        v = std::clamp(val->get<float>(), 0.0f, 1.0f);
    if (UIControl* box = findDescendant(c, sl.boxControl)) {
        LayoutDim& axis = sl.vertical ? box->layout.offset.y : box->layout.offset.x;
        axis = LayoutDim{(v - 0.5f) * 100.0f, DimUnit::PercentParent, 0.0f}; // centre-anchored box
    }
    for (const std::string* name : {&sl.progressControl, &sl.progressHoverControl})
        if (UIControl* bar = findDescendant(c, *name); bar && bar->sprite) {
            bar->sprite->clipRatio = 1.0f - v;
            if (bar->sprite->clipDirection.empty()) bar->sprite->clipDirection = sl.vertical ? "down" : "left";
        }
}

} // namespace

namespace {

// For each windowed grid in a scroll view's content: the entries its view shows now, and a few rows
// either side, as the window its next expansion builds. True when one of them wants another window
// than it has built.
bool windowLongGrids(UIControl& c, const LayoutRect& view) {
    const bool isWindowed = c.grid && c.grid->entryCount >= 0 && !c.children.empty();
    if (!isWindowed) {
        bool isMoved = false;
        for (UIControl& child : c.children) isMoved = windowLongGrids(child, view) || isMoved;
        return isMoved;
    }

    constexpr int kMarginRows = 3;
    GridComponent& grid = *c.grid;
    const UIControl& first = c.children.front();
    const float rowHeight = first.rect.h;
    const int columns =
        static_cast<int>(std::count_if(c.children.begin(), c.children.end(), [&](const UIControl& child) {
            return std::fabs(child.rect.y - first.rect.y) < 0.5f;
        }));
    if (rowHeight <= 0 || columns <= 0) return false;

    // Where the grid's first row would be, the built ones starting some rows down it.
    const float top = first.rect.y - static_cast<float>(grid.windowFirst / columns) * rowHeight;
    const int firstRowInView = static_cast<int>(std::floor((view.y - top) / rowHeight));
    const int rowsInView = static_cast<int>(std::ceil(view.h / rowHeight));
    grid.wantedFirst = std::max(0, firstRowInView - kMarginRows) * columns;
    grid.wantedCount = (rowsInView + 2 * kMarginRows) * columns;

    // The window that wish comes to, against the one built.
    const int builtFirst = std::clamp(grid.wantedFirst, 0, std::max(0, grid.entryCount - 1));
    const int builtCount = std::min(grid.entryCount, builtFirst + grid.wantedCount) - builtFirst;
    return builtFirst != grid.windowFirst || builtCount != static_cast<int>(c.children.size());
}

bool applyScrollOffsets(UIControl& root, UIControl* parent) {
    bool isWindowMoved = false;
    if (root.scroll && root.common.visible) {
        ScrollViewComponent& sv = *root.scroll;
        UIControl* port = findDescendant(root, sv.viewport);
        UIControl* content = port ? findDescendant(*port, sv.content) : nullptr;
        if (port && content && port->rect.solved && content->rect.solved) {
            const float contentBottom = std::max(content->rect.y + content->rect.h, visibleBottom(*content));
            sv.maxOffset = std::max(0.0f, contentBottom - (port->rect.y + port->rect.h));
            sv.offset = std::clamp(sv.offset, 0.0f, sv.maxOffset);
            if (sv.offset > 0.0f) shiftSubtree(*content, -sv.offset);
            isWindowMoved = windowLongGrids(*content, port->rect);
            // Scrollbar thumb: sized to the visible fraction, placed by the scroll fraction.
            UIControl* track = findDescendant(root, sv.track);
            UIControl* box = findDescendant(root, sv.box);
            const float contentH = contentBottom - content->rect.y;
            if (track && box && track->rect.solved && box->rect.solved && contentH > 0.0f) {
                const float visible = std::min(1.0f, port->rect.h / contentH);
                const float h = std::max(8.0f, track->rect.h * visible);
                const float t = sv.maxOffset > 0.0f ? sv.offset / sv.maxOffset : 0.0f;
                const float dy = track->rect.y + (track->rect.h - h) * t - box->rect.y;
                box->rect.h = h;
                shiftSubtree(*box, dy);
            }
            // ScrollViewComponent's #scrollbar_hit_bottom, for view bindings naming the scroll panel (the
            // EULA's Accept appears once the text is read to the end): on the view and its wrapper.
            const bool bottom = sv.offset >= sv.maxOffset - 1.0f;
            root.bag.set("#scrollbar_hit_bottom", bottom);
            if (parent) parent->bag.set("#scrollbar_hit_bottom", bottom);
        }
    }
    for (UIControl& ch : root.children) isWindowMoved = applyScrollOffsets(ch, &root) || isWindowMoved;
    return isWindowMoved;
}

} // namespace

bool applyScrollOffsets(UIControl& root) { return applyScrollOffsets(root, nullptr); }

void applyFollowsCursor(UIControl& root, Vec2 pointer) {
    if (root.layout.followsCursor && root.rect.solved) {
        shiftSubtreeXY(root, pointer.x - (root.rect.x + root.rect.w * 0.5f),
                       pointer.y - (root.rect.y + root.rect.h * 0.5f));
        return;
    }
    for (UIControl& ch : root.children) applyFollowsCursor(ch, pointer);
}

void applySliderStates(UIControl& root) {
    if (root.slider) poseSlider(root);
    for (UIControl& ch : root.children) applySliderStates(ch);
}

std::optional<UiAction> UiInteraction::describeHot(const UIControl& root) const {
    // (found by id: the tree may have changed since the last update)
    const UIControl* hot = mHeldIds[kHot] ? findById(root, mHeldIds[kHot]) : nullptr;
    if (!hot) return std::nullopt;
    return makeAction(root, *hot, true);
}

} // namespace brera
