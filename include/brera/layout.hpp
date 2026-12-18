// JSON-UI layout solver. Resolves a built UIControl tree into pixel rectangles
// for a given viewport, as the format's layout constraints work: per-control
// X/Y/Width/Height variables whose values are computed
// from the size/offset/anchor grammar + stack-panel flow + min/max clamps, resolved by an
// iterative fixpoint (satisfy any variable whose dependencies are ready; repeat until no
// progress; leftovers = under-constrained/cyclic). Writes each control's `rect`.
//
// We reproduce the engine's *results*, not its
// internal encoding of the terms. Leaf intrinsic sizes (text/texture) are
// not known without a font, so `default`/content sizing of leaves is then 0.
#pragma once
#include "brera/control.hpp"

#include <cstddef>

namespace brera {
class Localizer; // translates label text for that measurement
}

namespace brera {

struct IFont;     // font.hpp — label text measurement for content sizing

struct LayoutStats {
    size_t controls = 0;   // controls visited
    size_t solved = 0;     // controls whose X/Y/W/H all resolved
    size_t unsolved = 0;   // controls with at least one unresolved variable (cyclic/under-constrained)
    size_t sweeps = 0;     // passes over the tree the solver made
};

// Solves layout for `root` filling a `screenW` x `screenH` viewport (top-left origin),
// writing `rect` on every control in the tree. The root is placed at (0,0) with the
// viewport size.
//
// `font` (optional): when given, a `default`-sized label leaf sizes to its measured text (via
// measureLabel), so bottom/right/centre anchoring and alignment land correctly. Without it, label
// leaves content-size to 0 (the earlier behavior). `loc` localizes that measurement to match the draw.
//
// `insets`: margins (viewport px) the root keeps clear of — a phone's unsafe areas. The root is then
// the viewport minus them (the UI is sized to the safe zone),
// and only screen_fill_* reaches past them to the viewport's edges —
// so a header's background runs up under the notch while its title stays below it.
struct LayoutInsets {
    float left = 0.0f, top = 0.0f, right = 0.0f, bottom = 0.0f;
};
LayoutStats solveLayout(UIControl& root, float screenW, float screenH, const IFont* font = nullptr,
                        const Localizer* loc = nullptr, const LayoutInsets& insets = {});

} // namespace brera
