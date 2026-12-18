#include "brera/resolver.hpp"

#include "brera/expression.hpp"
#include "brera/property_bag.hpp"

#include <cctype>
#include <string>
#include <vector>

namespace brera {

using nlohmann::json;

namespace {

// A variable's "|default" suffix — written doubled in places ("$selectable_content|default|default" in
// a grid of selectable offers), which is still a default: every segment is "default".
bool defaultSuffix(const std::string& rest) {
    size_t start = 0;
    while (true) {
        const size_t bar = rest.find('|', start);
        if (rest.compare(start, bar == std::string::npos ? std::string::npos : bar - start, "default") != 0)
            return false;
        if (bar == std::string::npos) return true;
        start = bar + 1;
    }
}

constexpr int kMaxDepth = 64;

bool isVarChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

// True if the whole string is exactly "$name" (name = [A-Za-z0-9_]+), returning the name.
bool isExactVarRef(const std::string& s, std::string& name) {
    if (s.size() < 2 || s[0] != '$') return false;
    for (size_t i = 1; i < s.size(); ++i)
        if (!isVarChar(s[i])) return false;
    name = s.substr(1);
    return true;
}

// Renders a scalar JSON value for textual substitution inside a larger string/key.
std::string scalarToString(const json& v) {
    if (v.is_string()) return v.get<std::string>();
    if (v.is_boolean()) return v.get<bool>() ? "true" : "false";
    if (v.is_number_integer()) return std::to_string(v.get<long long>());
    if (v.is_number_unsigned()) return std::to_string(v.get<unsigned long long>());
    if (v.is_number_float()) {
        return numberText(v.get<double>()); // "2.000000" → "2"
    }
    return {};
}

// Textually replaces each "$name" occurrence in `s` with the scalar value of that
// variable (if present and scalar); unknown or non-scalar vars are left verbatim.
std::string substituteTextual(const std::string& s, const std::map<std::string, json>& scope) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        if (s[i] == '$' && i + 1 < s.size() && isVarChar(s[i + 1])) {
            size_t j = i + 1;
            while (j < s.size() && isVarChar(s[j])) ++j;
            std::string name = s.substr(i + 1, j - i - 1);
            auto it = scope.find(name);
            if (it != scope.end() && (it->second.is_string() || it->second.is_boolean() || it->second.is_number())) {
                out += scalarToString(it->second);
            } else {
                out += s.substr(i, j - i); // leave "$name" untouched
            }
            i = j;
        } else {
            out += s[i++];
        }
    }
    return out;
}

// Fold a build-time-constant string concatenation — e.g. ('textures/icons/' + stat_name)
// or ('#' + stat_name) — into the literal it denotes ("textures/icons/blocks_placed",
// "#blocks_placed"), writing it to `out` and returning true. These arise when a $variable (now a
// bareword after substitution) sits inside a molang `(...)` string expression (the profile stat tiles
// build their icon texture, value #binding, and tooltip button id this way). We fold ONLY '+' of quoted
// strings and identifier barewords; an unquoted #data-ref, a space/operator other than '+', a nested
// paren, or an unresolved $ aborts the fold and leaves the string for the runtime expression evaluator
// (so "(not #x)", "(#a + #b)", "($v = '0')" are untouched). Faithful: the engine resolves $-variable
// expressions at build time, so by the time a screen is instantiated these are constants.
bool foldConstConcat(const std::string& in, std::string& out) {
    auto trimmed = [](const std::string& t) {
        size_t a = t.find_first_not_of(" \t");
        if (a == std::string::npos) return std::string();
        return t.substr(a, t.find_last_not_of(" \t") - a + 1);
    };
    std::string s = trimmed(in);
    if (s.size() < 2 || s.front() != '(' || s.back() != ')') return false;
    const std::string inner = s.substr(1, s.size() - 2);
    // Split on top-level '+', honoring quotes (these expressions have no nested parens).
    std::vector<std::string> toks;
    std::string cur;
    char quote = 0;
    for (char ch : inner) {
        if (quote) {
            cur += ch;
            if (ch == quote) quote = 0;
        } else if (ch == '\'' || ch == '"') {
            quote = ch;
            cur += ch;
        } else if (ch == '(' || ch == ')') return false; // nested — not a flat concat
        else if (ch == '+') {
            toks.push_back(cur);
            cur.clear();
        } else cur += ch;
    }
    if (quote) return false; // unterminated string literal
    toks.push_back(cur);
    std::string result;
    for (const std::string& raw : toks) {
        const std::string t = trimmed(raw);
        if (t.empty()) return false;
        if (t.size() >= 2 && (t.front() == '\'' || t.front() == '"') && t.back() == t.front()) {
            result += t.substr(1, t.size() - 2); // quoted string literal
        } else {
            // A resolved $var's text. Inside a real concatenation it may hold spaces (the sidebar
            // buttons' "Challenges Button" in ($sidebar_button_animation_name + ' Label')); a lone
            // token with spaces is a boolean expression ("(not true)", "(a and b)"), not a string.
            const bool spaced = t.find(' ') != std::string::npos;
            if (spaced && toks.size() < 2) return false;
            for (const char* kw : {"not ", " and ", " or "})
                if (spaced && (" " + t + " ").find(kw) != std::string::npos) return false;
            for (char ch : t)
                if (!isVarChar(ch) && ch != ' ') return false; // a #ref, '=' or other operator
            result += t;
        }
    }
    out = std::move(result);
    return true;
}

// Recursively substitutes variables through a value. A value that is exactly "$name"
// becomes the variable's full JSON value (any type); embedded "$name" are textual.
// Object keys that start with '$' are assignment directives and are left untouched;
// other keys (e.g. "child@$var") are substituted textually.
json substituteValue(const json& v, const std::map<std::string, json>& scope) {
    if (v.is_string()) {
        const std::string s = v.get<std::string>();
        std::string name;
        if (isExactVarRef(s, name)) {
            auto it = scope.find(name);
            if (it == scope.end()) return v; // unresolved — leave as "$name"
            // Follow a chain of var refs (e.g. $item_collection_name -> $inv_collection ->
            // "#inventory_items"): a `$a: "$b"` assignment resolved before `$b` was in scope stores
            // the ref verbatim, so resolve it here at use time. Guarded against cycles.
            const json* cur = &it->second;
            std::string next;
            for (int guard = 0; guard < 32 && cur->is_string() && isExactVarRef(cur->get<std::string>(), next);
                 ++guard) {
                auto jt = scope.find(next);
                if (jt == scope.end()) break; // dangling ref — return the last known value
                cur = &jt->second;
            }
            return *cur;
        }
        // A variable expression with no live (#) properties — neither written in it nor named by its
        // $vars — evaluated now with its $vars as literals:
        // a server pack's "$container_title": "($container_title - 'sell_')" (string subtraction) or
        // "$max_item_index": "($sell_deny_index + 1)". (Text pasted in unquoted would not parse.)
        if (s.size() >= 3 && s.front() == '(' && s.back() == ')' && s.find('$') != std::string::npos &&
            s.find('#') == std::string::npos) {
            std::string lit;
            bool ok = true;
            for (size_t i = 0; i < s.size();) {
                if (s[i] != '$') {
                    lit += s[i++];
                    continue;
                }
                size_t j = i + 1;
                while (j < s.size() && (std::isalnum(static_cast<unsigned char>(s[j])) || s[j] == '_')) ++j;
                auto it = scope.find(s.substr(i + 1, j - i - 1));
                if (it == scope.end()) {
                    ok = false;
                    break;
                }
                const json& val = it->second;
                if (val.is_number() || val.is_boolean()) {
                    lit += val.dump();
                } else if (val.is_string() && val.get<std::string>().find('\'') == std::string::npos &&
                           !val.get<std::string>().starts_with('#')) { // a #property: a live binding, not text
                    lit += "'" + val.get<std::string>() + "'";
                } else {
                    ok = false;
                    break;
                }
                i = j;
            }
            if (ok) {
                const json r = UiExpression::parse(lit).evaluate(PropertyBag{});
                if (r.is_number() || r.is_string() || r.is_boolean()) return r;
            }
        }
        const std::string sub = (s.find('$') != std::string::npos) ? substituteTextual(s, scope) : s;
        std::string folded;
        if (foldConstConcat(sub, folded)) return json(folded); // ('a' + bareword) → "abareword"
        // Variable arithmetic, evaluated once its $vars are in: a server HUD's property_bag
        // "#start_index_index": "($size_prefix_length + 1 + ($variable_index * 4))" is a number.
        if (sub != s && sub.size() >= 3 && sub.front() == '(' && sub.back() == ')' &&
            sub.find_first_not_of("0123456789.+-*/() ") == std::string::npos) {
            const json r = UiExpression::parse(sub).evaluate(PropertyBag{});
            if (r.is_number()) return r;
        }
        return sub == s ? v : json(sub);
    }
    if (v.is_array()) {
        json a = json::array();
        for (const auto& e : v) a.push_back(substituteValue(e, scope));
        return a;
    }
    if (v.is_object()) {
        json o = json::object();
        for (auto it = v.begin(); it != v.end(); ++it) {
            std::string key = it.key();
            if (!key.empty() && key[0] != '$' && key.find('$') != std::string::npos)
                key = substituteTextual(key, scope);
            o[key] = substituteValue(it.value(), scope);
        }
        return o;
    }
    return v;
}

// Deep-merge: objects merge recursively (b wins); arrays and scalars are replaced by b.
json deepMerge(const json& a, const json& b) {
    if (a.is_object() && b.is_object()) {
        json r = a;
        for (auto it = b.begin(); it != b.end(); ++it) {
            auto found = r.find(it.key());
            if (found != r.end() && found->is_object() && it.value().is_object())
                r[it.key()] = deepMerge(*found, it.value());
            else r[it.key()] = it.value();
        }
        return r;
    }
    return b;
}

// Evaluates the static `ignored` directive after variable substitution. Supports bool
// literals, "true"/"false" strings, and "(not <bool>)". Runtime "#"-expressions (not a
// static ignore) return false (keep the control).
bool staticIgnored(const json& v) {
    if (v.is_boolean()) return v.get<bool>();
    if (!v.is_string()) return false;
    std::string s = v.get<std::string>();
    auto trim = [](std::string& t) {
        while (!t.empty() && std::isspace(static_cast<unsigned char>(t.front()))) t.erase(t.begin());
        while (!t.empty() && std::isspace(static_cast<unsigned char>(t.back()))) t.pop_back();
    };
    trim(s);
    if (s == "true") return true;
    if (s == "false") return false;
    if (s.size() >= 5 && s.front() == '(' && s.back() == ')') {
        std::string inner = s.substr(1, s.size() - 2);
        trim(inner);
        if (inner.starts_with("not")) {
            std::string arg = inner.substr(3);
            trim(arg);
            if (arg == "true") return false;  // (not true)
            if (arg == "false") return true;  // (not false)
        }
    }
    return false; // unresolved / runtime — do not drop at build time
}

// Evaluates a `variables` entry's `requires` condition against the variable scope. It is the
// binding-expression grammar (not/and/or/=, quoted literals) over $vars, so each "$name" is
// rewritten to a "#name" property ref and evaluated by UiExpression against a bag holding those
// variables' values. An unknown variable is null (false), like an unset engine flag.
bool requiresHolds(const json& cond, const std::map<std::string, json>& scope) {
    if (cond.is_boolean()) return cond.get<bool>();
    if (!cond.is_string()) return false;
    const std::string src = cond.get<std::string>();
    std::string expr;
    PropertyBag bag;
    for (size_t i = 0; i < src.size();) {
        if (src[i] != '$') {
            expr += src[i++];
            continue;
        }
        size_t j = i + 1;
        while (j < src.size() && isVarChar(src[j])) ++j;
        const std::string name = src.substr(i + 1, j - i - 1);
        expr += "#" + name;
        if (auto it = scope.find(name); it != scope.end()) bag.set("#" + name, it->second);
        i = j;
    }
    const json v = UiExpression::parse(expr).evaluate(bag);
    if (v.is_boolean()) return v.get<bool>();
    if (v.is_number()) return v.get<double>() != 0.0;
    return false;
}

} // namespace

const json& UiResolver::buildMerged(const std::string& qualified, int depth) {
    static const json kEmpty = json::object();
    auto cached = mMergeCache.find(qualified);
    if (cached != mMergeCache.end()) return cached->second;

    if (depth > kMaxDepth) {
        mWarnings.push_back("inheritance too deep (cycle?) at " + qualified);
        return kEmpty;
    }
    const RawDef* def = mDoc.find(qualified);
    if (!def) {
        // A ref still containing '$' is an uninstantiated template placeholder (its value
        // is only supplied when a parent instantiates it with that variable) — benign when
        // resolving a template standalone. A '$'-free ref that is missing is a real gap.
        if (qualified.find('$') != std::string::npos)
            mWarnings.push_back("template needs instantiation (var ref): " + qualified);
        else mWarnings.push_back("unresolved ref: " + qualified);
        return kEmpty;
    }
    json base = def->parentRef.empty() ? json::object() : buildMerged(def->parentRef, depth + 1);
    json merged = deepMerge(base, def->body);
    auto [it, _] = mMergeCache.emplace(qualified, std::move(merged));
    return it->second;
}

std::optional<UIResolvedDef> UiResolver::resolveNode(const std::string& localName, const json& merged,
                                                     const VarScope& inherited, const std::string& currentNs) {
    // 1. Build the variable scope and strip `$` directives from the body.
    VarScope scope = inherited;
    json cleaned = json::object();
    std::vector<std::pair<std::string, json>> plains, defaults;
    if (merged.is_object()) {
        for (auto it = merged.begin(); it != merged.end(); ++it) {
            const std::string& k = it.key();
            if (!k.empty() && k[0] == '$') {
                std::string expr = k.substr(1);
                auto bar = expr.find('|');
                if (bar != std::string::npos && defaultSuffix(expr.substr(bar + 1)))
                    defaults.emplace_back(expr.substr(0, bar), it.value());
                else plains.emplace_back(bar == std::string::npos ? expr : expr.substr(0, bar), it.value());
            } else if (k != "variables") {
                cleaned[k] = it.value();
            }
        }
    }
    for (auto& [name, v] : plains) scope[name] = substituteValue(v, scope);      // override
    for (auto& [name, v] : defaults)                                             // fill-if-absent
        if (!scope.contains(name)) scope[name] = substituteValue(v, scope);

    // 1b. Conditional `variables`: each entry whose `requires` holds assigns its $vars, in order
    // (later entries win), e.g. a button's content picks its background control
    // and glow from `($background_style = 'color')` / `($glow_style = 'white')`.
    if (merged.is_object() && merged.contains("variables")) {
        const json& vars = merged["variables"];
        const json list = vars.is_array() ? vars : json::array({vars});
        for (const json& entry : list) {
            if (!entry.is_object() || !requiresHolds(entry.value("requires", json(true)), scope)) continue;
            for (auto it = entry.begin(); it != entry.end(); ++it) {
                const std::string& k = it.key();
                if (k.empty() || k[0] != '$') continue;
                std::string name = k.substr(1);
                const auto bar = name.find('|');
                const bool isDefault = bar != std::string::npos && defaultSuffix(name.substr(bar + 1));
                if (bar != std::string::npos) name = name.substr(0, bar);
                if (isDefault && scope.contains(name)) continue;
                scope[name] = substituteValue(it.value(), scope);
            }
        }
    }

    // 2. Substitute variables through the remaining properties (and keys).
    json sub = substituteValue(cleaned, scope);

    // 3. Static `ignored` → drop this control. `ignored` is a resolve-time expression over $vars (the
    // same grammar as a `variables` entry's `requires`): "($label_icon = '')", "(not $flag)",
    // "$is_publish". Evaluate the authored expression against the scope; fall back to the substituted
    // literal forms ("true" / "(not false)").
    if (cleaned.contains("ignored")) {
        const json& raw = cleaned["ignored"];
        if (staticIgnored(sub["ignored"]) || (raw.is_string() && requiresHolds(raw, scope))) return std::nullopt;
    }

    // 3b. A `visible` written as an expression over $vars ("(not $action_button_visible)", the boosts
    // info panel's store button) is resolved the same way, to the boolean the factory reads — when the
    // scope has every variable it names (otherwise it keeps the factory's default, visible). A parent
    // may have substituted it already: its literal forms ("(not true)") are read the same.
    if (auto v = sub.find("visible"); v != sub.end() && v->is_string()) {
        const std::string& e = v->get<std::string>();
        bool known = true;
        for (size_t i = e.find('$'); known && i != std::string::npos; i = e.find('$', i + 1)) {
            size_t j = i + 1;
            while (j < e.size() && isVarChar(e[j])) ++j;
            known = scope.contains(e.substr(i + 1, j - i - 1));
        }
        const std::string& raw = cleaned.contains("visible") && cleaned["visible"].is_string()
                                     ? cleaned["visible"].get_ref<const std::string&>()
                                     : e;
        if (known && raw.find('(') != std::string::npos) sub["visible"] = requiresHolds(raw, scope);
        else if (e == "true" || e == "false") sub["visible"] = e == "true";
    }

    // 4. Assemble the resolved node.
    UIResolvedDef out;
    out.name = localName;
    out.typeName = sub.value("type", std::string{});
    out.type = controlTypeFromString(out.typeName);
    if (sub.contains("bindings")) out.bindings = sub["bindings"];
    if (sub.contains("grid_item_template") || sub.contains("factory") || out.type == ControlType::Factory)
        out.scope = std::make_shared<const VarScope>(scope); // items resolve in the container's scope

    if (sub.contains("controls") && sub["controls"].is_array()) {
        for (const auto& item : sub["controls"]) {
            if (!item.is_object() || item.empty()) continue;
            auto first = item.begin(); // controls are single-key { "name@parent": {...} }
            std::string cname, cparent;
            // Substitute `$vars` in the control key itself. substituteValue already does this for
            // keys that don't start with '$', but a control whose NAME is a variable produces a key
            // like "$icon@$icon" that starts with '$' (so it was skipped as if it were a `$var`
            // assignment directive) — here we know it's a control key, so resolve it. Idempotent for
            // already-substituted keys. Without this such a control never inherits its parent def
            // (e.g. the header icon's "$header_icon_control@$header_icon_control" → header_image).
            const std::string ckey = substituteTextual(first.key(), scope);
            auto at = ckey.find('@');
            if (at == std::string::npos) {
                cname = ckey;
            } else {
                cname = ckey.substr(0, at);
                cparent = ckey.substr(at + 1);
                // A ref that is still bare here came from a `$var` substituting to an
                // unqualified control name; it resolves in the current namespace.
                if (!cparent.empty() && cparent[0] != '$' && cparent.find('.') == std::string::npos)
                    cparent = currentNs + "." + cparent;
            }
            if (auto child = resolveRef(cname, cparent, first.value(), scope, currentNs, 0))
                out.children.push_back(std::move(*child));
        }
    }

    // 5. props = everything except the consumed directives.
    for (auto it = sub.begin(); it != sub.end(); ++it) {
        const std::string& k = it.key();
        if (k == "type" || k == "controls" || k == "bindings" || k == "ignored") continue;
        out.props[k] = it.value();
    }
    // An animation named without its namespace ("uv": "@anim_guy_walk") is the current namespace's.
    auto qualifyAnim = [&](json& v) {
        if (v.is_string() && v.get_ref<const std::string&>().size() > 1 && v.get_ref<const std::string&>()[0] == '@' &&
            v.get_ref<const std::string&>().find('.') == std::string::npos && !currentNs.empty())
            v = "@" + currentNs + "." + v.get_ref<const std::string&>().substr(1);
    };
    for (const char* key : {"offset", "size", "alpha", "uv", "color", "clip_ratio"})
        if (auto v = out.props.find(key); v != out.props.end()) qualifyAnim(*v);
    if (auto a = out.props.find("anims"); a != out.props.end() && a->is_array())
        for (json& v : *a) qualifyAnim(v);
    return out;
}

std::optional<UIResolvedDef> UiResolver::resolveRef(const std::string& localName, const std::string& parentRef,
                                                    const json& inlineBody, const VarScope& inherited,
                                                    const std::string& currentNs, int depth) {
    json base = parentRef.empty() ? json::object() : buildMerged(parentRef, depth + 1);
    json merged = inlineBody.is_object() ? deepMerge(base, inlineBody) : base;
    // Descending into a named template, bare refs inside it belong to that template's
    // namespace; otherwise keep the enclosing namespace.
    std::string ns = currentNs;
    if (!parentRef.empty())
        if (const RawDef* pd = mDoc.find(parentRef)) ns = pd->ns;
    return resolveNode(localName, merged, inherited, ns);
}

UIResolvedDef UiResolver::resolve(const std::string& qualified) { return resolveWithVars(qualified, {}); }

UIResolvedDef UiResolver::resolveWithVars(const std::string& qualified, const VarScope& vars) {
    VarScope scope(mDoc.globals().begin(), mDoc.globals().end());
    // Engine-provided input-mode variable. The screens are laid out for touch, so `$touch` is true: the
    // scroll views take their touch variant (no track, the scroll box hidden — the device captures show
    // no scrollbar) and the common back button its touch padding. Our pointer still scrolls them (wheel
    // or drag). It gates the `ignored:"$touch"` / `"(not $touch)"` branches the base UI uses to pick a
    // mouse vs touch variant — `common.scrolling_panel` has BOTH a scroll_mouse and scroll_touch child,
    // and without `$touch` defined neither `ignored` fires, so both would build and the whole scrolling
    // subtree (the inventory grid, its items, …) would be duplicated.
    if (!scope.contains("touch")) scope["touch"] = true;
    // (No $health_feature_enabled here: the base screen defaults it false and only the in-game play
    // HUD sets it true, so the menu screens show no info-mode "i" button and the home hex has no health
    // bar — as in the device captures.)
    // A release (publish) build: `ignored: "$is_publish"` drops the dev-only UI (the settings' Dev
    // Settings button, debug panels) as on device.
    if (!scope.contains("is_publish")) scope["is_publish"] = true;
    // The chat background opacity setting (its default): the HUD's chat lines' backdrop, and where
    // their fade-out starts. Without it the backdrop reads as fully opaque.
    if (!scope.contains("chat_background_opacity")) scope["chat_background_opacity"] = 0.5;
    // Set per screen by a settings controller from the platform; without one neither applies:
    // no people-occlusion AR support, and no
    // store "restore purchases" requirement.
    if (!scope.contains("platform_people_occlusion_supported")) scope["platform_people_occlusion_supported"] = false;
    if (!scope.contains("requires_restore_button")) scope["requires_restore_button"] = false;
    for (const auto& [k, v] : vars) scope[k] = v; // the screen controller's screen variables
    return resolve(qualified, scope);
}

UIResolvedDef UiResolver::resolve(const std::string& qualified, const VarScope& scope) {
    const RawDef* def = mDoc.find(qualified);
    if (!def) {
        mWarnings.push_back("resolve: unknown control " + qualified);
        UIResolvedDef stub;
        stub.name = qualified;
        return stub;
    }
    if (auto n = resolveRef(def->name, def->parentRef, def->body, scope, def->ns, 0)) return std::move(*n);
    UIResolvedDef stub; // top-level ignored (unusual) — return an empty stub
    stub.name = def->name;
    return stub;
}

} // namespace brera
