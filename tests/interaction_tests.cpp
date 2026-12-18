// The interaction layer — hit-testing (layer/visibility/clip), hover/press/activate on
// a pointer, button state → child-control visibility, and spatial focus navigation. Pure CPU: it
// builds synthetic laid-out control trees (rects pre-solved) so the state machine is exercised
// without a pack, a window, or the GPU — the same way the host will drive it with a mouse or, later,
// a VR laser cursor collapsed to the same brera::UiInputFrame.
#include "brera/control.hpp"
#include "brera/interaction.hpp"

#include <cmath>
#include <cstdio>
#include <optional>
#include <vector>

static int g_fail = 0;
static void expect(bool c, const char* m) {
    if (!c) {
        std::printf("  FAIL: %s\n", m);
        g_fail++;
    } else std::printf("  ok:   %s\n", m);
}

// A child panel used as a button's state control (default/hover/pressed/locked).
static brera::UIControl stateChild(const std::string& name, brera::LayoutRect rect) {
    brera::UIControl c;
    c.name = name;
    c.type = brera::ControlType::Panel;
    c.rect = rect;
    c.common.visible = true;
    return c;
}

// A `button` at `rect`, with the four standard state children (each filling the button) and a
// pressed-mapping to `action`.
static brera::UIControl makeButton(const std::string& name, brera::LayoutRect rect, const std::string& action) {
    brera::UIControl b;
    b.name = name;
    b.type = brera::ControlType::Button;
    b.rect = rect;
    b.common.visible = true;
    b.common.enabled = true;
    b.button = brera::ButtonComponent{}; // default/hover/pressed/locked names
    brera::InputComponent in;
    if (!action.empty()) in.buttonMappings.push_back({"button.menu_select", action, "pressed"});
    b.input = in;
    brera::LayoutRect fill{0, 0, rect.w, rect.h, true}; // children laid out at the button's extent
    fill.x = rect.x;
    fill.y = rect.y;
    b.children.push_back(stateChild("default", fill));
    b.children.push_back(stateChild("hover", fill));
    b.children.push_back(stateChild("pressed", fill));
    b.children.push_back(stateChild("locked", fill));
    return b;
}

// Is the named state child the only visible one among the four?
static bool onlyVisible(const brera::UIControl& button, const std::string& which) {
    for (const auto& ch : button.children) {
        bool state = ch.name == "default" || ch.name == "hover" || ch.name == "pressed" || ch.name == "locked";
        if (!state) continue;
        if ((ch.name == which) != ch.common.visible) return false;
    }
    return true;
}

static brera::UIControl* child(brera::UIControl& c, const std::string& n) {
    for (auto& ch : c.children)
        if (ch.name == n) return &ch;
    return nullptr;
}

int main() {
    std::printf("interaction tests\n");

    // Two side-by-side buttons under a root panel: A at [0,0 100x100], B at [100,0 100x100].
    auto buildRoot = []() {
        brera::UIControl root;
        root.name = "root";
        root.type = brera::ControlType::Panel;
        root.rect = {0, 0, 200, 100, true};
        root.children.push_back(makeButton("a", {0, 0, 100, 100, true}, "action.a"));
        root.children.push_back(makeButton("b", {100, 0, 100, 100, true}, "action.b"));
        return root;
    };

    // --- hit-testing: point → control, misses, visibility ---
    {
        brera::UIControl root = buildRoot();
        expect(hitTest(root, {50, 50}) == &root.children[0], "hit centre of A → button A");
        expect(hitTest(root, {150, 50}) == &root.children[1], "hit centre of B → button B");
        expect(hitTest(root, {-5, 50}) == nullptr, "point outside all buttons → null");
        expect(hitTest(root, {100, 50}) == &root.children[1], "shared edge belongs to B (half-open)");
        root.children[0].common.visible = false;
        expect(hitTest(root, {50, 50}) == nullptr, "hidden button is not hit");
    }

    // --- hit-testing: higher accumulated layer wins; tie → later in document order ---
    {
        brera::UIControl root = buildRoot();
        brera::UIControl overlay = makeButton("overlay", {0, 0, 200, 100, true}, "action.o");
        overlay.common.layer = 5; // above both base buttons
        root.children.push_back(std::move(overlay));
        expect(hitTest(root, {50, 50}) == &root.children[2], "higher-layer overlay wins the hit");

        brera::UIControl root2 = buildRoot();
        // Two same-layer buttons overlapping at (50,50): the later sibling draws on top → wins.
        root2.children[1].rect = {0, 0, 100, 100, true}; // move B over A
        expect(hitTest(root2, {50, 50}) == &root2.children[1], "equal layer → later document-order sibling wins");
    }

    // --- hover: pointer over A (not pressed) → A shows hover, B shows default ---
    {
        brera::UIControl root = buildRoot();
        brera::UiInteraction ix;
        brera::UiInputFrame f;
        f.pointer.present = true;
        f.pointer.pos = {50, 50};
        ix.setInput(f);
        auto acts = ix.update(root);
        expect(acts.empty(), "hover alone fires no action");
        expect(ix.hot() == &root.children[0], "hot = button A");
        expect(onlyVisible(root.children[0], "hover"), "A shows its hover control");
        expect(onlyVisible(root.children[1], "default"), "B rests on default");
    }

    // --- press then release over the same button → one activation with the mapped button id ---
    {
        brera::UIControl root = buildRoot();
        brera::UiInteraction ix;
        brera::UiInputFrame f;
        f.pointer.present = true;
        f.pointer.pos = {50, 50};

        f.pointer.pressed = true; // press edge
        ix.setInput(f);
        auto a1 = ix.update(root);
        expect(a1.empty(), "press alone fires no action (waits for release)");
        expect(ix.pressed() == &root.children[0], "A is armed as pressed");
        expect(onlyVisible(root.children[0], "pressed"), "A shows its pressed control while held");

        f.pointer.pressed = false; // release edge, still over A
        ix.setInput(f);
        auto a2 = ix.update(root);
        expect(a2.size() == 1, "release over A fires exactly one action");
        if (a2.size() == 1) {
            expect(a2[0].control == &root.children[0], "action names control A");
            expect(a2[0].buttonId == "action.a", "action carries the mapped to_button_id");
            expect(a2[0].fromPointer, "action marked as a pointer click");
        }
        expect(ix.pressed() == nullptr, "press is cleared after release");
    }

    // --- press on A, drag off, release over B → no activation (press/release target differ) ---
    {
        brera::UIControl root = buildRoot();
        brera::UiInteraction ix;
        brera::UiInputFrame f;
        f.pointer.present = true;

        f.pointer.pos = {50, 50};
        f.pointer.pressed = true;
        ix.setInput(f);
        ix.update(root); // press on A

        f.pointer.pos = {150, 50}; // dragged over B
        f.pointer.pressed = false; // release
        ix.setInput(f);
        auto acts = ix.update(root);
        expect(acts.empty(), "release over a different control fires nothing");
    }

    // --- locked button: disabled → shows locked, swallows the click ---
    {
        brera::UIControl root = buildRoot();
        root.children[0].common.enabled = false;
        brera::UiInteraction ix;
        brera::UiInputFrame f;
        f.pointer.present = true;
        f.pointer.pos = {50, 50};
        f.pointer.pressed = true;
        ix.setInput(f);
        ix.update(root);
        expect(onlyVisible(root.children[0], "locked"), "disabled A shows locked control");
        f.pointer.pressed = false;
        ix.setInput(f);
        auto acts = ix.update(root);
        expect(acts.empty(), "disabled button does not activate");
    }

    // --- focus navigation: directional move + activate, no pointer ---
    {
        brera::UIControl root = buildRoot();
        brera::UiInteraction ix;
        brera::UiInputFrame f; // no pointer present

        f.nav.right = true; // first nav picks an initial focus
        ix.setInput(f);
        ix.update(root);
        expect(ix.focused() == &root.children[0], "first nav focuses A");
        expect(onlyVisible(root.children[0], "hover"), "focused A shows hover (focus highlight)");

        f.nav = brera::NavInput{};
        f.nav.right = true; // move right A → B
        ix.setInput(f);
        ix.update(root);
        expect(ix.focused() == &root.children[1], "nav right moves focus A → B");

        f.nav = brera::NavInput{};
        f.nav.left = true; // move back B → A
        ix.setInput(f);
        ix.update(root);
        expect(ix.focused() == &root.children[0], "nav left moves focus B → A");

        f.nav = brera::NavInput{};
        f.nav.activate = true; // confirm focused A
        ix.setInput(f);
        auto acts = ix.update(root);
        expect(acts.size() == 1 && acts[0].control == &root.children[0], "activate fires the focused control");
        if (acts.size() == 1) expect(!acts[0].fromPointer, "nav activation is not a pointer click");
    }

    // --- reset clears transient state ---
    {
        brera::UIControl root = buildRoot();
        brera::UiInteraction ix;
        brera::UiInputFrame f;
        f.pointer.present = true;
        f.pointer.pos = {50, 50};
        ix.setInput(f);
        ix.update(root);
        expect(ix.hot() == &root.children[0], "hot set before reset");
        ix.reset();
        expect(ix.hot() == nullptr && ix.pressed() == nullptr && ix.focused() == nullptr,
               "reset clears hot/pressed/focused");
    }

    // A full press → release click on `pos`.
    auto click = [](brera::UiInteraction& ix, brera::UIControl& root, brera::Vec2 pos) {
        brera::UiInputFrame f;
        f.pointer.present = true;
        f.pointer.pos = pos;
        f.pointer.pressed = true;
        ix.setInput(f);
        ix.update(root);
        f.pointer.pressed = false;
        ix.setInput(f);
        return ix.update(root);
    };

    // --- a click inside a collection item reports the item's index + the container's collection ---
    {
        brera::UIControl root;
        root.name = "root";
        root.rect = {0, 0, 200, 100, true};
        brera::UIControl list;
        list.name = "cards";
        list.rect = root.rect;
        list.props = {{"collection_name", "buildplates"}};
        for (int i = 0; i < 2; ++i) {
            brera::UIControl card;
            card.name = "grid_item";
            card.rect = {100.0f * i, 0, 100, 100, true};
            card.collectionIndex = i;
            card.children.push_back(makeButton("play", card.rect, "button.buildplate_play"));
            list.children.push_back(std::move(card));
        }
        root.children.push_back(std::move(list));
        brera::UiInteraction ix;
        std::vector<brera::UiAction> acts = click(ix, root, {150, 50});
        expect(acts.size() == 1 && acts[0].buttonId == "button.buildplate_play" && acts[0].collectionIndex == 1 &&
                   acts[0].collectionName == "buildplates",
               "collection item click: index 1 of 'buildplates'");
    }

    // --- radio toggles: clicking one checks it and unchecks the rest of its group ---
    {
        auto makeToggle = [](const std::string& n, brera::LayoutRect r, int forced) {
            brera::UIControl t;
            t.name = n;
            t.type = brera::ControlType::Toggle;
            t.rect = r;
            brera::ToggleComponent tg;
            tg.name = "tabs";
            tg.radio = true;
            tg.forcedIndex = forced;
            tg.checkedControl = "checked";
            tg.uncheckedControl = "unchecked";
            t.toggle = tg;
            brera::InputComponent in;
            in.buttonMappings.push_back({"button.menu_select", "button.menu_select", "pressed"});
            t.input = in;
            t.children.push_back(stateChild("checked", r));
            t.children.push_back(stateChild("unchecked", r));
            return t;
        };
        brera::UIControl root;
        root.name = "root";
        root.rect = {0, 0, 200, 100, true};
        root.children.push_back(makeToggle("t0", {0, 0, 100, 100, true}, 0));
        root.children.push_back(makeToggle("t1", {100, 0, 100, 100, true}, 1));
        brera::UiInteraction ix;
        ix.update(root); // first frame: default selection (index 0)
        expect(root.children[0].toggle->checked && !root.children[1].toggle->checked,
               "radio group: default-selected index 0 starts checked");
        std::vector<brera::UiAction> acts = click(ix, root, {150, 50});
        expect(!root.children[0].toggle->checked && root.children[1].toggle->checked,
               "radio group: clicking t1 checks it and unchecks t0");
        expect(acts.size() == 1 && acts[0].toggleState == std::optional<bool>(true) && acts[0].toggleIndex == 1 &&
                   acts[0].buttonId == "tabs",
               "toggle action: state, group index, toggle_name as the id");
        const brera::PropertyBag::Value* st = root.children[1].bag.get("#toggle_state");
        expect(st && st->is_boolean() && st->get<bool>(), "toggle mirrors its state into #toggle_state");
        expect(child(root.children[1], "checked")->common.visible &&
                   !child(root.children[1], "unchecked")->common.visible,
               "checked toggle shows its checked state child");
    }

    // --- slider: dragging sets the value (snapped to steps); posing moves the box + clips progress ---
    {
        brera::UIControl root;
        root.name = "root";
        root.rect = {0, 0, 200, 20, true};
        brera::UIControl sl;
        sl.name = "music";
        sl.type = brera::ControlType::Slider;
        sl.rect = {0, 0, 200, 20, true};
        brera::SliderComponent comp;
        comp.name = "music_volume";
        comp.steps = 5; // 0, .25, .5, .75, 1
        sl.slider = comp;
        sl.input = brera::InputComponent{};
        brera::UIControl box;
        box.name = "slider_box";
        brera::UIControl progress;
        progress.name = "slider_progress";
        progress.sprite = brera::SpriteComponent{};
        sl.children.push_back(box);
        sl.children.push_back(progress);
        root.children.push_back(sl);

        brera::UiInteraction ix;
        brera::UiInputFrame f;
        f.pointer.present = true;
        f.pointer.pos = {10, 10};
        f.pointer.pressed = true;
        ix.setInput(f);
        ix.update(root); // press lands on the slider
        f.pointer.pos = {140, 10};  // drag to 70% → snaps to .75
        ix.setInput(f);
        std::vector<brera::UiAction> acts = ix.update(root);
        bool found = false;
        for (const auto& a : acts)
            if (a.sliderValue && a.buttonId == "music_volume" && std::abs(*a.sliderValue - 0.75f) < 1e-5f) found = true;
        expect(found, "slider drag: value from the pointer, snapped to the steps (0.75)");

        root.children[0].bag.set("#slider_value", 0.75);
        brera::applySliderStates(root);
        const brera::UIControl& b = root.children[0].children[0];
        expect(b.layout.offset.x.unit == brera::DimUnit::PercentParent &&
                   std::abs(b.layout.offset.x.value - 25.0f) < 1e-4f,
               "slider pose: box centre at 75% of the track (offset +25% from centre)");
        expect(std::abs(root.children[0].children[1].sprite->clipRatio - 0.25f) < 1e-5f,
               "slider pose: progress clip ratio = 1 - value");
    }

    // --- held controls follow their control when its list grows (a new entry moves every row) ---
    // Each case holds something across frames, then the list gains an entry (its child vector moves),
    // then goes on: the held control is found again (under ASan, never read from freed memory).
    {
        auto grow = [](brera::UIControl& list) {
            list.children.shrink_to_fit(); // (no spare capacity: the next entry moves every row)
            list.children.push_back(makeButton("late", {0, 360, 400, 40, true}, "action.late"));
        };
        auto frame = [](brera::UiInteraction& ix, brera::UIControl& root, bool down, brera::Vec2 at,
                        bool secondary = false, brera::TextInput text = {}, bool navDown = false) {
            brera::UiInputFrame f;
            f.pointer.present = true;
            f.pointer.pos = at;
            f.pointer.pressed = down;
            f.pointer.secondary = secondary;
            f.text = text;
            f.nav.down = navDown;
            ix.setInput(f);
            return ix.update(root);
        };
        auto listRoot = []() {
            brera::UIControl root;
            root.name = "root";
            root.type = brera::ControlType::Panel;
            root.rect = {0, 0, 400, 400, true};
            brera::UIControl list;
            list.name = "list";
            list.type = brera::ControlType::Panel;
            list.rect = {0, 0, 400, 400, true};
            for (int i = 0; i < 4; ++i) {
                brera::UIControl row =
                    makeButton("row" + std::to_string(i), {0, static_cast<float>(i) * 40, 400, 40, true}, "action.row");
                row.input->buttonMappings.push_back(
                    {"button.menu_secondary_select", "action.row_secondary", "pressed"});
                list.children.push_back(std::move(row));
            }
            root.children.push_back(std::move(list));
            return root;
        };

        // Pressed (primary and secondary), hovered: the click lands on the row the press began on.
        {
            brera::UIControl root = listRoot();
            brera::UiInteraction ix;
            frame(ix, root, false, {100, 90});
            frame(ix, root, true, {100, 90}, true); // both buttons down on row 2
            grow(root.children[0]);
            frame(ix, root, true, {101, 91}, true); // held, a pixel off
            expect(ix.describeHot(root) && ix.describeHot(root)->controlName == "row2",
                   "list grows: the hovered row is still row 2");
            const auto acts = frame(ix, root, false, {101, 91}, false);
            bool primary = false, secondary = false;
            for (const auto& a : acts) {
                primary |= a.controlName == "row2" && a.buttonId == "action.row";
                secondary |= a.controlName == "row2" && a.buttonId == "action.row_secondary";
            }
            expect(primary && secondary, "list grows while pressed: both releases click the row the press began on");
        }
        // Pressed, then the row goes (the list rebuilt from new entries): the release clicks nothing.
        {
            brera::UIControl root = listRoot();
            brera::UiInteraction ix;
            frame(ix, root, true, {100, 90});
            brera::UIControl copy = root.children[0]; // a rebuilt list: new controls
            root.children[0] = copy;
            const auto acts = frame(ix, root, false, {100, 90});
            expect(acts.empty(), "the pressed row was replaced: its release clicks nothing");
        }
        // Focused (nav): the focus stays on its row; activate fires it.
        {
            brera::UIControl root = listRoot();
            brera::UiInteraction ix;
            frame(ix, root, false, {500, 500}, false, {}, true); // first nav: focus the first row
            const brera::UIControl* before = ix.focused();
            const std::string focusedName = before ? before->name : "";
            grow(root.children[0]);
            brera::UiInputFrame f;
            f.pointer.present = false;
            f.nav.activate = true;
            ix.setInput(f);
            const auto acts = ix.update(root);
            expect(!focusedName.empty() && acts.size() == 1 && acts[0].controlName == focusedName,
                   "list grows: the nav focus stays on its row");
        }
        // Gesture tracking: a held press on a gesture panel keeps publishing to it.
        {
            brera::UIControl root = listRoot();
            root.children[0].children[1].input->gestureTrackingButton = "button.turn";
            brera::UiInteraction ix;
            frame(ix, root, false, {100, 50});
            frame(ix, root, true, {100, 50});
            grow(root.children[0]);
            frame(ix, root, true, {103, 50});
            const auto* dx = root.children[0].children[1].bag.get("#gesture_mouse_delta_x");
            expect(dx && dx->is_number() && std::abs(dx->get<float>() - 3.0f) < 1e-4f,
                   "list grows: the gesture panel held keeps getting the pointer's motion");
        }
        // Drag scroll: a scroll view in the list keeps scrolling under the drag.
        {
            brera::UIControl root = listRoot();
            brera::UIControl sv;
            sv.name = "scroll_view";
            sv.type = brera::ControlType::ScrollView;
            sv.rect = {0, 160, 400, 100, true};
            sv.scroll = brera::ScrollViewComponent{};
            sv.scroll->maxOffset = 900.0f; // (as the last layout's scroll pass left it)
            brera::UIControl port, content;
            port.name = "scrolling_view_port";
            port.rect = sv.rect;
            content.name = "scrolling_content";
            content.rect = {0, 160, 400, 1000, true};
            port.children.push_back(std::move(content));
            sv.children.push_back(std::move(port));
            root.children[0].children.insert(root.children[0].children.begin(), std::move(sv));
            brera::UiInteraction ix;
            frame(ix, root, true, {200, 250});
            frame(ix, root, true, {200, 230}); // past the slop: a drag scroll
            const float offset = root.children[0].children[0].scroll->offset;
            grow(root.children[0]);
            frame(ix, root, true, {200, 200});
            expect(offset > 0.0f && std::abs(root.children[0].children[0].scroll->offset - (offset + 30.0f)) < 1e-3f,
                   "list grows: the dragged scroll view keeps scrolling");
        }
        // Editing: the edit box with the keyboard keeps taking the typing.
        {
            brera::UIControl root = listRoot();
            brera::UIControl& box = root.children[0].children[3];
            box.type = brera::ControlType::EditBox;
            box.editBox = brera::EditBoxComponent{};
            box.editBox->textBoxName = "#box";
            brera::UiInteraction ix;
            ix.focusEditBox(root, "#box");
            grow(root.children[0]);
            brera::TextInput t;
            t.typed = "hi";
            const auto acts = frame(ix, root, false, {500, 500}, false, t);
            expect(ix.editing() && acts.size() == 1 && acts[0].textValue && *acts[0].textValue == "hi" &&
                       root.children[0].children[3].editBox->text == "hi",
                   "list grows: the focused edit box keeps the typing");
        }
    }

    // --- scroll view: wheel + drag move the content (clamped), a drag doesn't click ---
    {
        auto panel = [](const std::string& n, brera::LayoutRect r) {
            brera::UIControl c;
            c.name = n;
            c.rect = r;
            return c;
        };
        brera::UIControl root = panel("root", {0, 0, 200, 100, true});
        brera::UIControl sv = panel("scroll_view", {0, 0, 200, 100, true});
        sv.type = brera::ControlType::ScrollView;
        sv.scroll = brera::ScrollViewComponent{};
        brera::UIControl port = panel("scrolling_view_port", {0, 0, 200, 100, true});
        brera::UIControl content = panel("scrolling_content", {0, 0, 200, 300, true});
        content.children.push_back(makeButton("card", {0, 20, 200, 40, true}, "button.card"));
        port.children.push_back(std::move(content));
        sv.children.push_back(std::move(port));
        root.children.push_back(std::move(sv));
        auto& view = root.children[0];
        auto relayout = [&] { // what solveLayout would produce each frame: unscrolled rects
            view.children[0].children[0].rect = {0, 0, 200, 300, true};
            view.children[0].children[0].children[0].rect = {0, 20, 200, 40, true};
            brera::applyScrollOffsets(root);
        };
        brera::UiInteraction ix;
        relayout();
        brera::UiInputFrame f;
        f.pointer.present = true;
        f.pointer.pos = {100, 50};
        f.pointer.wheel = -1.0f; // scroll down one notch
        ix.setInput(f);
        ix.update(root);
        relayout();
        expect(view.scroll->offset > 0.0f && view.children[0].children[0].rect.y < 0.0f,
               "wheel scrolls the content up");
        f.pointer.wheel = -100.0f; // far past the end
        ix.setInput(f);
        ix.update(root);
        relayout();
        expect(std::abs(view.scroll->offset - 200.0f) < 1e-3f, "scroll clamps at content - viewport (200)");

        // Drag down by 50 from the card: scrolls back 50 and the release is not a click.
        f.pointer.wheel = 0.0f;
        f.pointer.pressed = true;
        f.pointer.pos = {100, 30};
        ix.setInput(f);
        ix.update(root);
        f.pointer.pos = {100, 80};
        ix.setInput(f);
        ix.update(root);
        f.pointer.pressed = false;
        ix.setInput(f);
        std::vector<brera::UiAction> acts = ix.update(root);
        relayout();
        expect(std::abs(view.scroll->offset - 150.0f) < 1e-3f && acts.empty(),
               "drag scrolls by its distance, no click");
    }

    // --- a container slot: right click, shift click and a key over it pick their own mappings ---
    {
        brera::UIControl root = buildRoot();
        brera::InputComponent& in = *root.children[0].input;
        in.buttonMappings = {{"button.menu_select", "button.container_take_all_place_all", "pressed"},
                             {"button.menu_secondary_select", "button.container_take_half_place_one", "pressed"},
                             {"button.menu_auto_place", "button.container_auto_place", "pressed"},
                             {"button.menu_inventory_drop", "button.drop_one", "pressed"},
                             {"", "button.container_slot_hovered", "pressed"}};
        brera::UiInteraction ix;
        brera::UiInputFrame f;
        f.pointer.present = true;
        f.pointer.pos = {50, 50};
        auto click = [&](bool secondary, bool shift) {
            f.pointer.secondary = secondary;
            f.pointer.pressed = !secondary;
            f.pointer.autoPlace = shift;
            ix.setInput(f);
            ix.update(root);
            f.pointer.pressed = f.pointer.secondary = false;
            ix.setInput(f);
            return ix.update(root);
        };
        auto acts = click(false, false);
        expect(acts.size() == 1 && acts[0].buttonId == "button.container_take_all_place_all",
               "click → take all / place all");
        acts = click(true, false);
        expect(acts.size() == 1 && acts[0].buttonId == "button.container_take_half_place_one",
               "right click → take half / place one");
        acts = click(false, true);
        expect(acts.size() == 1 && acts[0].buttonId == "button.container_auto_place", "shift click → auto place");
        acts = click(true, false);
        f.hoverButtons = {"button.menu_inventory_drop"};
        ix.setInput(f);
        acts = ix.update(root);
        expect(acts.size() == 1 && acts[0].buttonId == "button.drop_one", "Q over the slot → drop one");
        f.hoverButtons.clear();
        f.pointer.pos = {150, 50}; // B maps no secondary button
        acts = click(true, false);
        expect(acts.empty(), "right click on a plain button does nothing");
        acts = click(false, true);
        expect(acts.size() == 1 && acts[0].buttonId == "action.b", "shift click on a plain button is a click");
    }

    // --- follows_cursor: centred on the pointer, and clicks pass through it ---
    {
        brera::UIControl root = buildRoot();
        brera::UIControl held = makeButton("held", {0, 0, 16, 16, true}, "");
        held.layout.followsCursor = true;
        root.children.push_back(std::move(held));
        brera::applyFollowsCursor(root, {150, 40});
        const brera::UIControl& h = root.children[2];
        expect(h.rect.x == 142 && h.rect.y == 32 && h.children[0].rect.x == 142,
               "the held icon (and its children) centre on the pointer");
        expect(hitTest(root, {150, 40}) == &root.children[1], "the slot under it takes the hit");
    }

    // --- a click shorter than a frame: press and release between two polls still clicks ---
    {
        brera::UIControl root = buildRoot();
        brera::UiInteraction ix;
        brera::PointerButtonQueue q;
        bool last = false;
        std::vector<brera::UiAction> acts;
        // One host poll: the queued edges, the live button (up again by now), the live cursor.
        auto frame = [&](bool live, brera::Vec2 livePos) {
            brera::UiInputFrame f;
            f.pointer.present = true;
            f.pointer.pressed = last = q.next(last, live, livePos, f.pointer.pos);
            ix.setInput(f);
            for (const brera::UiAction& a : ix.update(root)) acts.push_back(a);
        };
        frame(false, {150, 50}); // hovering B
        q.push(true, {50, 50});  // a tap on A, down and up before the next poll
        q.push(false, {50, 50});
        frame(false, {150, 50}); // the cursor has moved on to B by the time we poll
        frame(false, {150, 50});
        expect(acts.size() == 1 && acts[0].buttonId == "action.a",
               "a sub-frame tap on A clicks A (at the tap's position)");
        acts.clear();
        // A normal held click: the press is delivered, the live state holds it, then the release.
        q.push(true, {150, 50});
        frame(true, {150, 50});
        frame(true, {150, 50});
        q.push(false, {150, 50});
        frame(false, {150, 50});
        expect(acts.size() == 1 && acts[0].buttonId == "action.b", "a held click still clicks once");
        acts.clear();
        // Two taps between the same two polls: both land, a frame apart.
        q.push(true, {50, 50});
        q.push(false, {50, 50});
        q.push(true, {150, 50});
        q.push(false, {150, 50});
        for (int i = 0; i < 4; ++i) frame(false, {150, 50});
        expect(acts.size() == 2 && acts[0].buttonId == "action.a" && acts[1].buttonId == "action.b",
               "two quick taps are two clicks");
    }

    // --- edit box: a click focuses it, typing edits it (a text-changed event named by its
    // text_box_name), the text shows in its text control with a caret, a press elsewhere lets it go ---
    {
        brera::UIControl root;
        root.name = "root";
        root.type = brera::ControlType::Panel;
        root.rect = {0, 0, 200, 100, true};
        brera::UIControl box = makeButton("name_box", {0, 0, 100, 100, true}, "button.text_edit_box_selected");
        box.type = brera::ControlType::EditBox;
        box.editBox = brera::EditBoxComponent{};
        box.editBox->textBoxName = "#modal_text_input";
        box.editBox->maxLength = 5;
        brera::UIControl label = stateChild("display_text", {0, 0, 100, 100, true});
        label.bag.set("#item_name", std::string("Ab"));
        box.children.push_back(label);
        root.children.push_back(box);
        root.children.push_back(makeButton("other", {100, 0, 100, 100, true}, "action.other"));
        brera::UiInteraction ix;
        auto step = [&](bool down, brera::Vec2 at, brera::TextInput text = {}) {
            brera::UiInputFrame f;
            f.pointer.present = true;
            f.pointer.pos = at;
            f.pointer.pressed = down;
            f.text = text;
            ix.setInput(f);
            return ix.update(root);
        };
        step(true, {50, 50});
        step(false, {50, 50});
        expect(ix.editing() && root.children[0].editBox->text == "Ab",
               "edit box: a click focuses it, from the text it shows");
        brera::TextInput t;
        t.typed = "cdefg";
        auto acts = step(false, {50, 50}, t);
        expect(acts.size() == 1 && acts[0].buttonId == "#modal_text_input" && acts[0].textValue &&
                   *acts[0].textValue == "Abcde",
               "edit box: typing sends its text, up to max_length");
        brera::TextInput bs;
        bs.backspaces = 2;
        acts = step(false, {50, 50}, bs);
        expect(acts.size() == 1 && *acts[0].textValue == "Abc", "edit box: backspace erases");
        brera::applyEditBoxes(root, 0.1f);
        const auto* shown = root.children[0].children.back().bag.get("#item_name");
        expect(shown && shown->get<std::string>() == "Abc_", "edit box: the text control shows it with a caret");
        step(true, {150, 50});
        step(false, {150, 50});
        expect(!ix.editing(), "edit box: a press elsewhere lets it go");
        step(true, {50, 50});
        step(false, {50, 50});
        brera::TextInput enter;
        enter.enter = true;
        step(false, {50, 50}, enter);
        expect(!ix.editing(), "edit box: Enter leaves a single-line box");
    }

    (void)child; // (helper kept for debugging)
    std::printf(g_fail ? "FAILED (%d)\n" : "all passed\n", g_fail);
    return g_fail ? 1 : 0;
}
