#include "brera/binding.hpp"

#include "brera/factory.hpp" // parseLayoutDim (bound #size)
#include "brera/log.hpp"

#include "brera/expression.hpp"

#include <algorithm>
#include <vector>

namespace brera {

using Value = nlohmann::json;

namespace {

bool asBool(const Value& v, bool def) {
    if (v.is_boolean()) return v.get<bool>();
    if (v.is_number()) return v.get<double>() != 0.0;
    if (v.is_string()) return v.get<std::string>() == "true";
    return def;
}

// Coerce a bound value to a control's #visible, faithfully to the engine. A binding whose
// condition fires ALWAYS writes its target with the resolved source value; an unresolved #source is
// null, and Bedrock reads #visible as a bool, which coerces null (and any non-truthy value) to FALSE. So a control
// whose #visible is bound to a property no controller provides is HIDDEN — not left at its JSON default. This is why
// the engine's screen controllers always publish every gating flag (e.g. #header_exit_button_visible for the header
// close button); our offline controllers must do the same.
bool asVisible(const Value& v) {
    if (v.is_boolean()) return v.get<bool>();
    if (v.is_number()) return v.get<double>() != 0.0;
    if (v.is_string()) return v.get<std::string>() == "true";
    return false; // null / unresolved / unconvertible → hidden
}
float asFloat(const Value& v, float def) {
    if (v.is_number()) return v.get<float>();
    if (v.is_boolean()) return v.get<bool>() ? 1.0f : 0.0f;
    return def;
}

// Reflects a written render property onto the modeled component fields, so layout and
// drawing observe binding-driven state without re-reading the bag.
bool reflect(UIControl& c, const std::string& prop, const Value& v) {
    if (prop == "#visible") {
        c.common.visible = asVisible(v);
        return true;
    }
    if (prop == "#enabled") {
        c.common.enabled = asBool(v, c.common.enabled);
        return true;
    }
    if (prop == "#alpha") {
        c.common.alpha = asFloat(v, c.common.alpha);
        return true;
    }
    // A bound draw layer (a selected inventory slot binds `1 + 25 * #is_selected` so its enlarged
    // frame draws over the neighbouring slots).
    if (prop == "#layer" && (v.is_number() || v.is_boolean())) {
        c.common.layer = static_cast<int>(asFloat(v, static_cast<float>(c.common.layer)));
        return true;
    }
    if (prop == "#selected") {
        c.common.selected = asBool(v, c.common.selected);
        return true;
    }
    if (prop == "#text" && c.text && v.is_string()) {
        c.text->text = v.get<std::string>();
        return true;
    }
    if (prop == "#texture" && c.sprite) {
        // A fired binding always writes its target: an unresolved source (null) is an empty texture —
        // nothing drawn — not the JSON default (e.g. an activity-log row's optional background image
        // over a white backdrop would otherwise paint a white slab).
        if (v.is_string()) c.sprite->texture = v.get<std::string>();
        else if (v.is_null()) c.sprite->texture.clear();
        return true;
    }
    if (prop == "#size" && v.is_array() && v.size() >= 2) { // a bound size, in the size grammar
        c.layout.size.x = parseLayoutDim(v[0]);
        c.layout.size.y = parseLayoutDim(v[1]);
        return true;
    }
    if (prop == "#clip_ratio" && c.sprite) { // clamped 0..1
        c.sprite->clipRatio = std::clamp(asFloat(v, 0.0f), 0.0f, 1.0f);
        return true;
    }
    if (prop == "#animation_percent" && c.sprite) {
        c.sprite->animationPercent = asFloat(v, 0.0f);
        return true;
    }
    if (prop == "#color" && v.is_array() && v.size() >= 3) {
        Vec4 col{v[0].get<float>(), v[1].get<float>(), v[2].get<float>(), v.size() >= 4 ? v[3].get<float>() : 1.0f};
        if (c.sprite) {
            c.sprite->color = col;
            return true;
        }
        if (c.text) {
            c.text->color = col;
            return true;
        }
    }
    return false;
}

// The target property name a binding writes to. Bedrock's `binding_name_override` DEFAULTS to the
// `binding_name`, so a binding with no override writes back under its own source name — this is the
// `text: "#player_name"` + `{ binding_name: "#player_name" }` pattern (the value lands in the
// control's bag under "#player_name", and the text/texture property, itself a "#ref", reads it at
// draw). We only default when the source is a single `#ref` (an expression source has no single
// target and is left unwritten, as before).
//
// The override may also be an EXPRESSION over its one target property — the pack's
// "(not #visible)" (60 uses: e.g. `#season_active` → hide when active), "(#visible =
// $visible_when_selected)" (tab selected/unselected) and "(#text)". It maps the source value onto
// the target: the expression is evaluated with the target property bound to the source value, and
// the result is written to that property. `transform` receives that expression (empty = identity).
std::string targetProperty(const Binding& b, UiExpression* transform = nullptr) {
    if (!b.targetPropertyName.empty()) return b.targetPropertyName;        // full-form view binding
    if (!b.bindingNameOverride.empty()) {
        const UiExpression& e = UiExpression::cached(b.bindingNameOverride);
        if (!e.singleProperty().empty()) return e.singleProperty();        // "#visible" etc.
        if (e.properties().size() != 1) return {};                         // no single target
        std::string target = e.properties().front();
        if (transform) *transform = std::move(e);
        return target;
    }
    return UiExpression::cached(b.bindingName).singleProperty();            // default: the source name
}

const UIControl* findNamed(const UIControl& c, const std::string& name) {
    if (c.name == name) return &c;
    for (const UIControl& ch : c.children)
        if (const UIControl* f = findNamed(ch, name)) return f;
    return nullptr;
}

// The control a view binding's source_control_name refers to: searched in the scope of each
// ancestor in turn, nearest first (so a sibling or cousin wins over a same-named control elsewhere
// on the screen) — e.g. a tab panel reading its tab toggle's #toggle_state.
const UIControl* findSourceControl(const std::vector<const UIControl*>& ancestors, const std::string& name) {
    for (size_t i = ancestors.size(); i-- > 0;)
        if (const UIControl* f = findNamed(*ancestors[i], name)) return f;
    return nullptr;
}

void applyControl(UIControl& c, const PropertyBag& globals, ScreenController* controller, BindingStats& stats,
                  const PropertyBag* item, int itemIndex, std::vector<const UIControl*>& ancestors,
                  const UnansweredBindingFn* unanswered) {
    ++stats.controls;
    // A grid-item instance root introduces its entry's data for itself and its descendants; deeper
    // controls inherit the nearest such ancestor's item (collection bindings read from it).
    const PropertyBag* myItem = c.collectionIndex >= 0 ? &c.collectionItem : item;
    int myIndex = c.collectionIndex >= 0 ? c.collectionIndex : itemIndex;
    // Outside any collection item, a control whose collection / collection_details binding names a
    // collection the controller supplies reads that collection's first entry. The engine asks the
    // controller's collection binder with no item index; a static section of a screen (the skin
    // picker's "Default" / "Recent" packs, each a one-entry pack collection) is answered that way.
    if (!myItem && controller)
        for (const auto& b : c.bindings) {
            if ((b.bindingType != "collection" && b.bindingType != "collection_details") ||
                b.bindingCollectionName.empty())
                continue;
            const Collection* col = controller->getCollection(b.bindingCollectionName);
            if (col && !col->empty()) {
                myItem = &col->front();
                myIndex = 0; // its #collection_index
                break;
            }
        }
    // A `{"binding_type": "collection_details"}` entry puts this control's plain (global) bindings in
    // its collection item's context: they read the entry's values (the making hub's per-slot
    // #item_locked / #item_empty / #recipe_item_id_aux), falling back to the screen globals for names
    // the entry does not carry.
    bool details = false;
    for (const auto& b : c.bindings) details = details || b.bindingType == "collection_details";
    // ...and gives the control its entry's #collection_index (a factory row's view binding hides the
    // rows below a first index: `#collection_index > $min_item_index`).
    if (details && myIndex >= 0) c.bag.set("#collection_index", myIndex);
    for (const auto& b : c.bindings) {
        UiExpression transform;
        std::string target = targetProperty(b, &transform);
        if (target.empty()) continue;
        // A name that is still a variable ("$toggle_enabled_binding_name": the template's caller set none)
        // names no binder: nothing is written, and the control keeps its JSON value.
        if (const std::string& named = !b.sourcePropertyName.empty() ? b.sourcePropertyName : b.bindingName;
            !named.empty() && named[0] == '$')
            continue;

        Value val;
        const std::string& type = b.bindingType;
        if (type == "collection") {
            // Read the named value from this item's entry bag. Outside a collection (no
            // item), it resolves to null — exactly as an out-of-collection control would.
            const std::string& src = !b.sourcePropertyName.empty() ? b.sourcePropertyName : b.bindingName;
            // The source may be an expression over the entry's values ("(not #is_locked)").
            if (myItem) val = UiExpression::cached(src).evaluate(*myItem);
        } else if (type == "none") {
            // static: binding_value (or binding_name) from the control's own property bag (its
            // property_bag), else the screen's. A plain #name neither has writes nothing, as a global
            // nobody answers: the control keeps its JSON value (an edit box's #text_edit_box_visible).
            const std::string& src = !b.bindingValue.empty() ? b.bindingValue : b.bindingName;
            const UiExpression& e = UiExpression::cached(src);
            const std::string single = e.singleProperty();
            if (!single.empty()) {
                if (const PropertyBag::Value* own = c.bag.get(single)) val = *own;
                else if (globals.has(single)) val = e.evaluate(globals);
                else continue;
            } else {
                val = e.evaluate(globals);
            }
        } else if (type == "view") {
            const std::string& srcProp = !b.sourcePropertyName.empty() ? b.sourcePropertyName : b.bindingName;
            if (b.invokeScreenController && controller) {
                const UiExpression& se = UiExpression::cached(srcProp);
                std::string name = se.singleProperty().empty() ? srcProp : se.singleProperty();
                if (!controller->getControllerValue(name, val)) val = Value();
            } else if (!b.sourceControlName.empty()) {
                // Another control's property (e.g. a toggle's #toggle_state driving a panel's #visible).
                if (const UIControl* src = findSourceControl(ancestors, b.sourceControlName)) {
                    // A value it doesn't hold comes from the property bag its control was created with
                    // (a factory entry's: the server form's modal popup reads #modal_title_text so).
                    const UiExpression& se = UiExpression::cached(srcProp);
                    const std::string single = se.singleProperty();
                    val = !single.empty() && !src->bag.has(single) && myItem && myItem->has(single)
                              ? *myItem->get(single)
                              : se.evaluate(src->bag);
                }
            } else {
                val = UiExpression::cached(srcProp).evaluate(c.bag); // view = read from this control's bag
            }
        } else if (type == "collection_details") {
            continue; // a scope marker, not a value binding
        } else {
            // default / "global": evaluate the source expression against the global bag — or, under
            // collection_details, against the item first.
            const UiExpression& e = UiExpression::cached(b.bindingName);
            // A plain #name the screen doesn't provide is the host's to rule on: kept (nothing is
            // written and the control keeps its JSON value) or read as unset.
            const std::string single = e.singleProperty();
            if (!single.empty() && !globals.has(single) && !(details && myItem && myItem->has(single))) {
                if (!controller || !controller->getControllerValue(single, val)) {
                    const UnansweredBinding rule =
                        unanswered && *unanswered ? (*unanswered)(single, target) : UnansweredBinding::Keep;
                    const bool isKept = rule == UnansweredBinding::Keep;
                    PORTA_TRACE(kLog, "unanswered{} {} -> {} on {}", isKept ? "" : " unset", single, target, c.name);
                    if (isKept) continue;

                    val = Value();
                }
            } else if (details && myItem) {
                val = e.evaluate(*myItem);
                if (val.is_null()) val = e.evaluate(globals);
            } else {
                val = e.evaluate(globals);
            }
        }

        if (!transform.empty()) { // expression override: f(source) with the target bound to the source
            PropertyBag in;
            in.set(target, val);
            val = transform.evaluate(in);
        }
        // A toggle's state binding with no value leaves it as clicked (a dropdown's "#<name>" state, which
        // nothing publishes: views bound to its #toggle_state read the open state).
        if (c.toggle && target == "#toggle_state" && val.is_null()) continue;
        c.bag.set(target, val);
        // A binder that sets several properties at once (the engine's binding lambdas write the bag
        // directly — #preview_skin sets #pack_id and #skin_idx): an object of "#name" keys also
        // writes each of its keys.
        if (val.is_object() && !val.empty()) {
            bool props = true;
            for (auto it = val.begin(); it != val.end() && props; ++it) props = !it.key().empty() && it.key()[0] == '#';
            if (props)
                for (auto it = val.begin(); it != val.end(); ++it) c.bag.set(it.key(), *it);
        }
        ++stats.evaluated;
        if (reflect(c, target, val)) ++stats.reflected;
    }
    // A label whose text is a "#name" no binding fills (the server form's "#form_text") shows the value
    // in the property bag the game created its control with — here its factory entry's — else the
    // screen's.
    if (c.text && c.text->text.size() > 1 && c.text->text[0] == '#' &&
        std::none_of(c.bindings.begin(), c.bindings.end(), [&](const auto& b) {
            const std::string& to = !b.bindingNameOverride.empty()  ? b.bindingNameOverride
                                    : !b.targetPropertyName.empty() ? b.targetPropertyName
                                                                    : b.bindingName;
            return to == c.text->text;
        })) {
        const PropertyBag::Value* v = myItem ? myItem->get(c.text->text) : nullptr;
        if (!v) v = globals.get(c.text->text);
        if (v) c.bag.set(c.text->text, *v);
    }
    ancestors.push_back(&c);
    for (auto& ch : c.children) applyControl(ch, globals, controller, stats, myItem, myIndex, ancestors, unanswered);
    ancestors.pop_back();
}

} // namespace

BindingStats applyBindings(UIControl& root, const PropertyBag& globals, ScreenController* controller,
                           const UnansweredBindingFn* unanswered) {
    BindingStats stats;
    std::vector<const UIControl*> ancestors;
    applyControl(root, globals, controller, stats, nullptr, -1, ancestors, unanswered);
    return stats;
}

} // namespace brera
