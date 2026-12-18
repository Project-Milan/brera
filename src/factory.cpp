#include "brera/factory.hpp"

#include <cstdlib>

namespace brera {

using nlohmann::json;

namespace {

// --- small typed readers over the resolved property object -----------------------------
const json* get(const json& props, const char* key) {
    if (!props.is_object()) return nullptr;
    auto it = props.find(key);
    return it == props.end() ? nullptr : &*it;
}
bool getBool(const json& props, const char* key, bool def) {
    const json* v = get(props, key);
    return (v && v->is_boolean()) ? v->get<bool>() : def;
}
int getInt(const json& props, const char* key, int def) {
    const json* v = get(props, key);
    return (v && v->is_number()) ? v->get<int>() : def;
}
float getFloat(const json& props, const char* key, float def) {
    const json* v = get(props, key);
    return (v && v->is_number()) ? v->get<float>() : def;
}
std::string getStr(const json& props, const char* key, const std::string& def = {}) {
    const json* v = get(props, key);
    return (v && v->is_string()) ? v->get<std::string>() : def;
}

AnchorPoint parseAnchor(const std::string& s, AnchorPoint def) {
    if (s == "top_left") return AnchorPoint::TopLeft;
    if (s == "top_middle") return AnchorPoint::TopMiddle;
    if (s == "top_right") return AnchorPoint::TopRight;
    if (s == "left_middle") return AnchorPoint::LeftMiddle;
    if (s == "center") return AnchorPoint::Center;
    if (s == "right_middle") return AnchorPoint::RightMiddle;
    if (s == "bottom_left") return AnchorPoint::BottomLeft;
    if (s == "bottom_middle") return AnchorPoint::BottomMiddle;
    if (s == "bottom_right") return AnchorPoint::BottomRight;
    return def;
}

// A "#RRGGBB" / "#AARRGGBB" hex color string (the packs use these in _global_variables, e.g.
// $entry_background_color = "#0B1432"; the 8-digit form leads with alpha, e.g.
// the item renderer's drop shadow "#7B0B1432" is that navy at alpha 0x7B).
bool hexColor(const std::string& s, Vec4& out) {
    if ((s.size() != 7 && s.size() != 9) || s[0] != '#') return false;
    float ch[4] = {1, 1, 1, 1};
    for (size_t i = 1, k = 0; i + 1 < s.size(); i += 2, ++k) {
        int v = 0;
        for (size_t j = i; j < i + 2; ++j) {
            char c = s[j];
            int d = (c >= '0' && c <= '9')   ? c - '0'
                    : (c >= 'a' && c <= 'f') ? c - 'a' + 10
                    : (c >= 'A' && c <= 'F') ? c - 'A' + 10
                                             : -1;
            if (d < 0) return false;
            v = v * 16 + d;
        }
        ch[k] = static_cast<float>(v) / 255.0f;
    }
    out = s.size() == 9 ? Vec4{ch[1], ch[2], ch[3], ch[0]} : Vec4{ch[0], ch[1], ch[2], 1.0f};
    return true;
}

// Named colors JSON-UI accepts as a string value (common subset), or a hex color. Unknown → white.
bool namedColor(const std::string& s, Vec4& out) {
    if (hexColor(s, out)) return true;
    if (s == "white") {
        out = {1, 1, 1, 1};
        return true;
    }
    if (s == "black") {
        out = {0, 0, 0, 1};
        return true;
    }
    if (s == "red") {
        out = {1, 0, 0, 1};
        return true;
    }
    if (s == "green") {
        out = {0, 1, 0, 1};
        return true;
    }
    if (s == "blue") {
        out = {0, 0, 1, 1};
        return true;
    }
    if (s == "yellow") {
        out = {1, 1, 0, 1};
        return true;
    }
    if (s == "nil") {
        out = {1, 1, 1, 1};
        return true;
    }
    return false;
}

// color: [r,g,b] / [r,g,b,a] / a named string.
bool parseColor(const json& props, const char* key, Vec4& out) {
    const json* v = get(props, key);
    if (!v) return false;
    if (v->is_array() && v->size() >= 3) {
        out.x = (*v)[0].get<float>();
        out.y = (*v)[1].get<float>();
        out.z = (*v)[2].get<float>();
        out.w = v->size() >= 4 ? (*v)[3].get<float>() : 1.0f;
        return true;
    }
    if (v->is_string()) return namedColor(v->get<std::string>(), out);
    return false;
}

std::optional<Vec2> parseVec2Px(const json& props, const char* key) {
    const json* v = get(props, key);
    if (v && v->is_array() && v->size() >= 2 && (*v)[0].is_number() && (*v)[1].is_number())
        return Vec2{(*v)[0].get<float>(), (*v)[1].get<float>()};
    return std::nullopt;
}

LayoutVec2 parseLayoutVec2(const json& props, const char* key, LayoutVec2 def) {
    const json* v = get(props, key);
    if (v && v->is_array() && v->size() >= 2) return {parseLayoutDim((*v)[0]), parseLayoutDim((*v)[1])};
    return def;
}

// --- component population ---------------------------------------------------------------
void populateCommon(const json& p, ControlCommon& c) {
    c.layer = getInt(p, "layer", 0);
    c.visible = getBool(p, "visible", true);
    c.enabled = getBool(p, "enabled", true);
    c.selected = getBool(p, "selected", false);
    c.alpha = getFloat(p, "alpha", 1.0f);
    c.propagateAlpha = getBool(p, "propagate_alpha", false);
    c.clipsChildren = getBool(p, "clips_children", false);
    c.allowClipping = getBool(p, "allow_clipping", true);
}

void populateLayout(const json& p, LayoutComponent& l) {
    l.anchorFrom = parseAnchor(getStr(p, "anchor_from"), AnchorPoint::Center);
    l.anchorTo = parseAnchor(getStr(p, "anchor_to"), AnchorPoint::Center);
    l.size = parseLayoutVec2(p, "size", l.size);
    l.offset = parseLayoutVec2(p, "offset", l.offset);
    l.minSize = parseLayoutVec2(p, "min_size", l.minSize);
    l.maxSize = parseLayoutVec2(p, "max_size", l.maxSize);
    l.contained = getBool(p, "contained", false);
    l.draggable = get(p, "draggable") && get(p, "draggable")->is_string(); // "horizontal"/"vertical"/"both"
    l.followsCursor = getBool(p, "follows_cursor", false);
    l.screenFillUp = getBool(p, "screen_fill_up", false);
    l.screenFillDown = getBool(p, "screen_fill_down", false);
    l.screenFillLeft = getBool(p, "screen_fill_left", false);
    l.screenFillRight = getBool(p, "screen_fill_right", false);
    l.useNewLayout = getBool(p, "use_new_layout", false);
    l.inheritMaxSiblingWidth = getBool(p, "inherit_max_sibling_width", false);
    l.inheritMaxSiblingHeight = getBool(p, "inherit_max_sibling_height", false);
    l.inheritedWidthScalar = getFloat(p, "inherited_width_scalar", 1.0f);
    l.inheritedHeightScalar = getFloat(p, "inherited_height_scalar", 1.0f);
}

SpriteComponent populateSprite(const json& p) {
    SpriteComponent s;
    s.texture = getStr(p, "texture");
    parseColor(p, "color", s.color); // (`alpha` is the control's own — common.alpha — not folded in here too)
    s.uv = parseVec2Px(p, "uv"); // ("@ns.anim": a uv animation, UIControl::propertyAnims)
    s.uvSize = parseVec2Px(p, "uv_size");
    if (const json* n = get(p, "nineslice_size")) {
        if (n->is_number()) s.ninesliceSize = {n->get<float>()};
        else if (n->is_array())
            for (const auto& e : *n)
                if (e.is_number()) s.ninesliceSize.push_back(e.get<float>());
    }
    s.clipDirection = getStr(p, "clip_direction");
    if (const json* cr = get(p, "clip_ratio"); cr && cr->is_number()) s.clipRatio = cr->get<float>();
    s.tiled = get(p, "tiled") != nullptr; // bool or "x"/"y"; presence ⇒ tiling on
    if (const json* ts = get(p, "tiled_scale");
        ts && ts->is_array() && ts->size() >= 2 && (*ts)[0].is_number() && (*ts)[1].is_number())
        s.tiledScale = {(*ts)[0].get<float>(), (*ts)[1].get<float>()};
    s.fill = getBool(p, "fill", false);
    // The default is keep-ratio (fit/letterbox), not stretch: keep_ratio defaults to true.
    // Plain images fit;
    // stretch only when the control explicitly sets keep_ratio=false (and no fill/tiled/9slice).
    s.keepRatio = getBool(p, "keep_ratio", true);
    s.grayscale = getBool(p, "grayscale", false);
    s.bilinear = getBool(p, "bilinear", false);
    return s;
}

TextComponent populateText(const json& p) {
    TextComponent t;
    t.text = getStr(p, "text");
    parseColor(p, "color", t.color);
    // (`alpha` is the control's own — common.alpha — not folded into the text colour too)
    t.fontType = getStr(p, "font_type");
    if (const json* fs = get(p, "font_size"); fs && fs->is_string()) t.fontSize = fs->get<std::string>();
    t.fontScaleFactor = getFloat(p, "font_scale_factor", 1.0f);
    t.textAlignment = getStr(p, "text_alignment");
    t.shadow = getBool(p, "shadow", false);
    parseColor(p, "shadow_color", t.shadowColor);
    if (const json* so = get(p, "shadow_offset");
        so && so->is_array() && so->size() >= 2 && (*so)[0].is_number() && (*so)[1].is_number())
        t.shadowOffset = {(*so)[0].get<float>(), (*so)[1].get<float>()};
    if (const json* oh = get(p, "override_height"); oh && oh->is_number()) t.overrideHeight = oh->get<int>();
    t.localize = getBool(p, "localize", true);
    t.hideHyphen = getBool(p, "hide_hyphen", false);
    if ((t.animateText = getBool(p, "animate_text", false))) // setAnimatedTextPerCharacterDelay
        if (const json* d = get(p, "per_character_delay"); d && d->is_number()) t.perCharacterDelay = d->get<float>();
    Vec4 lc;
    if (parseColor(p, "locked_color", lc)) t.lockedColor = lc;
    return t;
}

GridComponent populateGrid(const json& p) {
    GridComponent g;
    g.collectionName = getStr(p, "collection_name");
    if (const json* d = get(p, "grid_dimensions"); d && d->is_array() && d->size() >= 2)
        g.gridDimensions = std::array<int, 2>{(*d)[0].get<int>(), (*d)[1].get<int>()};
    g.gridDimensionBinding = getStr(p, "grid_dimension_binding");
    g.gridItemTemplate = getStr(p, "grid_item_template");
    g.maximumGridItems = getInt(p, "maximum_grid_items", -1);
    g.gridFillDirection = getStr(p, "grid_fill_direction");
    g.gridRescalingType = getStr(p, "grid_rescaling_type");
    g.connectionTemplate = getStr(p, "connection_template");
    g.connectionSize = getFloat(p, "connection_size", 0.0f);
    return g;
}

Binding parseBinding(const json& b) {
    // Guarded reads: a binding field may resolve to a non-string when a template is built
    // standalone (a `$var` falls back to a non-string default); it becomes a proper string
    // only once instantiated. Treat anything non-string as absent rather than throwing.
    Binding out;
    out.bindingName = getStr(b, "binding_name");
    out.bindingNameOverride = getStr(b, "binding_name_override");
    out.bindingType = getStr(b, "binding_type");
    out.bindingCondition = getStr(b, "binding_condition");
    out.bindingCollectionName = getStr(b, "binding_collection_name");
    out.bindingValue = getStr(b, "binding_value");
    out.sourcePropertyName = getStr(b, "source_property_name");
    out.targetPropertyName = getStr(b, "target_property_name");
    out.sourceControlName = getStr(b, "source_control_name");
    out.invokeScreenController = getBool(b, "invoke_screen_controller", false);
    return out;
}

} // namespace

LayoutDim parseLayoutDim(const json& v) {
    if (v.is_number()) return {v.get<float>(), DimUnit::Pixels, 0.0f};
    if (!v.is_string()) return {0.0f, DimUnit::Default, 0.0f};
    std::string s = v.get<std::string>();
    // trim whitespace
    auto trim = [](std::string& t) {
        while (!t.empty() && std::isspace(static_cast<unsigned char>(t.front()))) t.erase(t.begin());
        while (!t.empty() && std::isspace(static_cast<unsigned char>(t.back()))) t.pop_back();
    };
    trim(s);
    if (s == "fill") return {0.0f, DimUnit::Fill, 0.0f};
    if (s == "default") return {0.0f, DimUnit::Default, 0.0f};

    // Compound form "A<unit> ± Bpx" is a 2-term rule: split off a trailing +/- pixel addend
    // (the engine's layout rule is a sum of terms). Find a top-level +/- after position 0 — with or
    // without spaces: the packs also write "100%c+10px" / "100%c-20px" (journal page borders).
    float addPixels = 0.0f;
    std::string head = s;
    for (size_t i = 1; i < s.size(); ++i) {
        const char prev = s[i - 1];
        const bool afterTerm = std::isspace(static_cast<unsigned char>(prev)) || prev == '%' ||
                               std::isalpha(static_cast<unsigned char>(prev));
        if ((s[i] == '+' || s[i] == '-') && afterTerm && prev != 'e' && prev != 'E') {
            head = s.substr(0, i);
            std::string tail = s.substr(i + 1);
            float sign = s[i] == '-' ? -1.0f : 1.0f;
            addPixels = sign * std::strtof(tail.c_str(), nullptr); // "4px" → 4
            trim(head);
            break;
        }
    }

    auto pct = head.find('%');
    if (pct != std::string::npos) {
        float value = std::strtof(head.c_str(), nullptr);
        std::string suffix = head.substr(pct + 1);
        DimUnit unit = DimUnit::PercentParent;
        if (suffix == "c") unit = DimUnit::PercentContent;
        else if (suffix == "cm") unit = DimUnit::PercentContentMax;
        else if (suffix == "sm") unit = DimUnit::PercentSiblingMax;
        else if (suffix == "x") unit = DimUnit::PercentX;
        else if (suffix == "y") unit = DimUnit::PercentY;
        return {value, unit, addPixels};
    }
    char* end = nullptr;
    float num = std::strtof(head.c_str(), &end);
    if (end != head.c_str()) return {num + addPixels, DimUnit::Pixels, 0.0f};
    return {0.0f, DimUnit::Default, addPixels};
}

// Parse the `button_mappings` array into typed ButtonMappings (shared by button + input_panel).
std::vector<ButtonMapping> parseButtonMappings(const json& props) {
    std::vector<ButtonMapping> out;
    const json* arr = get(props, "button_mappings");
    if (!arr || !arr->is_array()) return out;
    for (const auto& m : *arr) {
        if (!m.is_object()) continue;
        ButtonMapping bm;
        bm.fromButtonId = getStr(m, "from_button_id");
        bm.toButtonId = getStr(m, "to_button_id");
        bm.mappingType = getStr(m, "mapping_type");
        out.push_back(std::move(bm));
    }
    return out;
}

// Attach the interaction components a control carries. Buttons always get a ButtonComponent;
// anything with button_mappings / cancel_all_input gets an InputComponent; anything with focus
// props gets a FocusComponent.
void populateInteraction(const UIResolvedDef& def, UIControl& c) {
    const json& p = def.props;

    if (def.type == ControlType::ScrollView) {
        ScrollViewComponent sv;
        sv.viewport = getStr(p, "scroll_view_port", "scrolling_view_port");
        sv.content = getStr(p, "scroll_content", "scrolling_content");
        sv.box = getStr(p, "scrollbar_box", "box");
        sv.track = getStr(p, "scrollbar_track", "track");
        if (const json* sp = get(p, "scroll_speed"); sp && sp->is_number()) sv.speed = sp->get<float>();
        c.scroll = std::move(sv);
    }

    // A dropdown is a toggle whose checked state shows its dropdown content.
    if (def.type == ControlType::Toggle || def.type == ControlType::Dropdown) {
        ToggleComponent t;
        t.dropdown = def.type == ControlType::Dropdown;
        t.name = getStr(p, "toggle_name");
        t.radio = getBool(p, "radio_toggle_group", false);
        t.defaultState = getBool(p, "toggle_default_state", false);
        t.forcedIndex = getInt(p, "toggle_group_forced_index", -1);
        t.defaultSelected = getInt(p, "toggle_group_default_selected", 0);
        t.onButton = getStr(p, "toggle_on_button");
        t.offButton = getStr(p, "toggle_off_button");
        t.checkedControl = getStr(p, "checked_control");
        t.uncheckedControl = getStr(p, "unchecked_control");
        t.checkedHoverControl = getStr(p, "checked_hover_control");
        t.uncheckedHoverControl = getStr(p, "unchecked_hover_control");
        t.checkedLockedControl = getStr(p, "checked_locked_control");
        t.uncheckedLockedControl = getStr(p, "unchecked_locked_control");
        t.checkedLockedHoverControl = getStr(p, "checked_locked_hover_control");
        t.uncheckedLockedHoverControl = getStr(p, "unchecked_locked_hover_control");
        c.toggle = std::move(t);
    }

    if (def.type == ControlType::Slider) {
        SliderComponent sl;
        sl.name = getStr(p, "slider_name");
        sl.boxControl = getStr(p, "slider_box_control", "slider_box");
        sl.progressControl = getStr(p, "progress_control", "slider_progress");
        sl.progressHoverControl = getStr(p, "progress_hover_control", "slider_progress_hover");
        sl.defaultControl = getStr(p, "default_control", "slider_bar_default");
        sl.hoverControl = getStr(p, "hover_control", "slider_bar_hover");
        sl.steps = std::max(1, getInt(p, "slider_steps", 1));
        sl.vertical = getStr(p, "slider_direction") == "vertical";
        c.slider = std::move(sl);
    }

    if (def.type == ControlType::EditBox) {
        EditBoxComponent e;
        e.textBoxName = getStr(p, "text_box_name", "");
        e.textControl = getStr(p, "text_control", "display_text");
        e.textType = getStr(p, "text_type", "ExtendedASCII");
        e.maxLength = getInt(p, "max_length", 14);
        e.multiline = getBool(p, "enabled_newline", false);
        c.editBox = std::move(e);
    }

    if (def.type == ControlType::Button || def.type == ControlType::EditBox) { // an edit box swaps the same four states
        ButtonComponent b;
        b.defaultControl = getStr(p, "default_control", "default");
        b.hoverControl = getStr(p, "hover_control", "hover");
        b.pressedControl = getStr(p, "pressed_control", "pressed");
        b.lockedControl = getStr(p, "locked_control", "locked");
        b.consumeEvents = getBool(p, "consume_event", true);
        c.button = std::move(b);
    }

    std::vector<ButtonMapping> mappings = parseButtonMappings(p);
    bool cancelAll = getBool(p, "cancel_all_input", false);
    std::string gestureButton = getStr(p, "gesture_tracking_button", "");
    if (!mappings.empty() || cancelAll || !gestureButton.empty() || def.type == ControlType::Button ||
        def.type == ControlType::Toggle || def.type == ControlType::Dropdown || def.type == ControlType::EditBox) {
        InputComponent in;
        in.buttonMappings = std::move(mappings);
        in.cancelAllInput = cancelAll;
        in.alwaysListenToInput = getBool(p, "always_listen_to_input", false);
        in.consumeEvent = getBool(p, "consume_event", true);
        in.gestureTrackingButton = std::move(gestureButton);
        c.input = std::move(in);
    }

    bool focusEnabled = getBool(p, "focus_enabled", false);
    if (focusEnabled || p.contains("focus_identifier") || p.contains("focus_change_up") ||
        p.contains("focus_change_down") || p.contains("focus_change_left") || p.contains("focus_change_right")) {
        FocusComponent f;
        f.focusEnabled = focusEnabled;
        f.focusIdentifier = getStr(p, "focus_identifier");
        f.focusChangeUp = getStr(p, "focus_change_up");
        f.focusChangeDown = getStr(p, "focus_change_down");
        f.focusChangeLeft = getStr(p, "focus_change_left");
        f.focusChangeRight = getStr(p, "focus_change_right");
        f.defaultFocusPrecedence = getInt(p, "default_focus_precedence", 0);
        f.focusWrapEnabled = getBool(p, "focus_wrap_enabled", false);
        f.focusMagnetEnabled = getBool(p, "focus_magnet_enabled", false);
        c.focus = std::move(f);
    }
}

UIControl buildControl(const UIResolvedDef& def) {
    UIControl c;
    c.name = def.name;
    c.type = def.type;
    c.typeName = def.typeName;
    c.props = def.props;
    c.templateScope = def.scope;

    populateCommon(def.props, c.common);
    populateLayout(def.props, c.layout);
    for (auto [key, property] :
         {std::pair{"offset", AnimatedProperty::Offset}, std::pair{"size", AnimatedProperty::Size},
          std::pair{"alpha", AnimatedProperty::Alpha}, std::pair{"uv", AnimatedProperty::Uv},
          std::pair{"color", AnimatedProperty::Color}, std::pair{"clip_ratio", AnimatedProperty::ClipRatio}}) {
        const std::string ref = getStr(def.props, key);
        if (ref.size() > 1 && ref[0] == '@')
            c.propertyAnims.push_back(PropertyAnim{.property = property, .anim = ref.substr(1)});
        if (const json* v = get(def.props, key); v && v->is_object() && v->contains("anim_type"))
            c.propertyAnims.push_back(PropertyAnim{.property = property, .inlineDef = *v});
    }
    // `anims`: animations that all start with the control, each writing what its type animates.
    if (const json* list = get(def.props, "anims"); list && list->is_array())
        for (const json& a : *list)
            if (a.is_string() && a.get<std::string>().size() > 1 && a.get<std::string>()[0] == '@')
                c.propertyAnims.push_back(
                    PropertyAnim{.property = AnimatedProperty::Any, .anim = a.get<std::string>().substr(1)});

    // The control's PropertyBag starts from its `property_bag`; bindings write over it. Custom
    // renderers read their parameters from here (hex gauge #inner_radius, paperdoll #skin_rotation).
    if (auto pb = def.props.find("property_bag"); pb != def.props.end() && pb->is_object())
        for (auto it = pb->begin(); it != pb->end(); ++it) c.bag.set(it.key(), *it);

    if (def.bindings.is_array())
        for (const auto& b : def.bindings)
            if (b.is_object()) c.bindings.push_back(parseBinding(b));

    switch (def.type) {
    case ControlType::Image: c.sprite = populateSprite(def.props); break;
    case ControlType::Label: c.text = populateText(def.props); break;
    case ControlType::StackPanel:
        c.stack = StackPanelComponent{getStr(def.props, "orientation") == "horizontal" ? Orientation::Horizontal
                                                                                       : Orientation::Vertical};
        break;
    case ControlType::Graph: c.grid = populateGrid(def.props); break; // a graph is a grid + connections
    case ControlType::Grid: {
        c.grid = populateGrid(def.props);
        // A grid sized by its collection (a "#get_grid_size" collection binding: the chat's command
        // suggestions) grows with its items along its fill direction, from its anchor: its extent there
        // is its rows' (as "100%c", which the grid layout rule sizes to the grid's cells). The
        // binding is a later addition to the format; the suggestions sit on the chat box and grow up, as in the game.
        for (const Binding& b : c.bindings)
            if (b.bindingType == "collection" && b.bindingName == "#get_grid_size") {
                LayoutDim& d = c.grid->gridFillDirection == "horizontal" ? c.layout.size.x : c.layout.size.y;
                d = LayoutDim{100.0f, DimUnit::PercentContent, 0.0f};
            }
        break;
    }
    case ControlType::Custom: c.customRenderer = getStr(def.props, "renderer"); break;
    default: break;
    }

    // Interaction components. button_mappings live on the InputComponent, which the engine
    // attaches to both `button` and `input_panel`; the button-state child names live on the
    // ButtonComponent; focus_* on the FocusComponent. Modelled on all control types that carry them.
    populateInteraction(def, c);
    // A plain toggle's state is its own from the start, over the bag's (common.toggle's property_bag says
    // true): what views bound to its #toggle_state — a dropdown's content — read on the first layout.
    if (c.toggle && (!c.toggle->radio || c.toggle->dropdown))
        c.bag.set("#toggle_state", !c.toggle->dropdown && c.toggle->defaultState);

    c.children.reserve(def.children.size());
    for (const auto& child : def.children) c.children.push_back(buildControl(child));

    // Button resting state: a `button` shows exactly one of its state controls at a time
    // (default/hover/pressed/locked), swapped by the interaction layer per frame (ui_interaction).
    // Here we set the baseline — rest on `default_control`, hide the other three — so a tree drawn
    // WITHOUT an interaction pass (unit tests, static previews) still looks right and doesn't stack
    // all four children (glow/bevel/icon drawn ~4×). applyButtonStates() overrides this each frame.
    if (c.button) {
        const ButtonComponent& b = *c.button;
        for (UIControl& ch : c.children)
            if (ch.name != b.defaultControl &&
                (ch.name == b.hoverControl || ch.name == b.pressedControl || ch.name == b.lockedControl))
                ch.common.visible = false;
    }
    return c;
}

} // namespace brera
