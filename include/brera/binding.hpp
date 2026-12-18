// JSON-UI binding pump. Evaluates each control's bindings
// and writes results into the control's PropertyBag, then reflects well-known render
// properties (#visible, #enabled, #alpha, #text, #texture, #color) onto the modeled
// component fields so layout/render see them. As the game binds: source #value/expression →
// target control property, by binding_type
// (global / view / static) — collection bindings are a follow-up.
#pragma once
#include "brera/control.hpp"
#include "brera/property_bag.hpp"
#include "brera/screen_controller.hpp"
#include <functional>
#include <string>

#include <cstddef>

namespace brera {

struct BindingStats {
    std::size_t controls = 0;
    std::size_t evaluated = 0;  // bindings applied (target written)
    std::size_t reflected = 0;  // bindings that updated a modeled render field
};

// What a global binding does with a name nothing provides: neither the screen's globals nor its
// controller has a value for it.
enum class UnansweredBinding {
    Keep,  // nothing is written: the control keeps its JSON value
    Unset, // the target reads as unset: a bound #visible hides, a bound text is empty
};

// The host's rule for one such name, given the property it would write. With no rule every
// unanswered name is kept.
using UnansweredBindingFn = std::function<UnansweredBinding(const std::string& name, const std::string& target)>;

// Applies all bindings in the tree against `globals` (the screen's global bag the
// controller filled). `controller` may be null (view/invoke bindings then resolve null).
BindingStats applyBindings(UIControl& root, const PropertyBag& globals, ScreenController* controller = nullptr,
                           const UnansweredBindingFn* unanswered = nullptr);

} // namespace brera
