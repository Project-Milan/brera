// JSON-UI control factory. Turns a resolved def tree (UIResolvedDef) into a
// UIControl tree with typed, populated components.
// Parsing only: no layout resolution, no binding evaluation.
#pragma once
#include "brera/control.hpp"
#include "brera/types.hpp"

namespace brera {

// Recursively builds a control (and its children) from a resolved def.
UIControl buildControl(const UIResolvedDef& def);

// Parses a single JSON-UI size/offset dimension token ("100%", "50%c", 24, "fill", …).
LayoutDim parseLayoutDim(const nlohmann::json& v);

} // namespace brera
