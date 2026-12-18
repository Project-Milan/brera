// JSON-UI templating resolver. Turns a raw UiDocument registry entry into a
// resolved control tree (UIResolvedDef) by:
//   • flattening the `@`-inheritance chain (deep-merge, most-derived wins),
//   • building the `$variable` scope (globals → inherited → `$x` overrides → `$x|default`
//     fallbacks) and substituting `$refs` in values AND keys (incl. `child@$var`),
//   • evaluating the static `ignored` directive to drop controls,
//   • splitting out `type`, `controls` (→ children) and `bindings`.
// No
// renderer, no layout, no binding evaluation — those are later phases.
#pragma once
#include "brera/document.hpp"
#include "brera/types.hpp"
#include "porta/lifetime.hpp"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace brera {

class UiResolver {
public:
    explicit UiResolver(const UiDocument& doc PORTA_LIFETIMEBOUND) : mDoc(doc) {}

    // Resolves a control/screen by fully-qualified name ("namespace.name"). On an unknown
    // name, returns an Unknown-typed stub and records a warning.
    UIResolvedDef resolve(const std::string& qualified);
    // Resolves `qualified` inside an existing variable scope (instead of the globals) — a grid's
    // item template, instantiated in the grid's scope (UIResolvedDef::scope).
    UIResolvedDef resolve(const std::string& qualified, const std::map<std::string, nlohmann::json>& scope);
    // Resolves `qualified` in the global scope with screen variables set on top (names without the
    // '$') — what a screen controller's addStaticScreenVars contributes ($vignette_scene, …).
    UIResolvedDef resolveWithVars(const std::string& qualified, const std::map<std::string, nlohmann::json>& vars);

    const std::vector<std::string>& warnings() const { return mWarnings; }
    void clearWarnings() { mWarnings.clear(); }

private:
    using VarScope = std::map<std::string, nlohmann::json>;

    // Flattens the inheritance chain rooted at `qualified` into a single JSON body
    // (unsubstituted). Cached. Missing refs warn and contribute an empty base.
    const nlohmann::json& buildMerged(const std::string& qualified, int depth);

    // Resolves a node from an already-merged body + the scope inherited from its parent.
    // `currentNs` is the namespace a bare (var-substituted) child ref resolves in.
    // Returns nullopt if the node is statically `ignored`.
    std::optional<UIResolvedDef> resolveNode(const std::string& localName, const nlohmann::json& merged,
                                             const VarScope& inherited, const std::string& currentNs);

    // Resolves a (localName, parentRef, inlineBody) reference — the form used both at the
    // top level and for each entry of a `controls` list. `parentRef` is already qualified.
    std::optional<UIResolvedDef> resolveRef(const std::string& localName, const std::string& parentRef,
                                            const nlohmann::json& inlineBody, const VarScope& inherited,
                                            const std::string& currentNs, int depth);

    const UiDocument& mDoc;
    std::map<std::string, nlohmann::json> mMergeCache;
    std::vector<std::string> mWarnings;
};

} // namespace brera
