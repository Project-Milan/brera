#include "brera/layout.hpp"

#include "brera/draw.hpp" // measureLabel — label content-sizing from the font
#include "brera/font.hpp" // kNoWrapWidth

#include <algorithm>
#include <optional>
#include <vector>

namespace brera {

namespace {

enum Axis { AX_X = 0, AX_Y = 1, AX_W = 2, AX_H = 3 };

// Anchor fractions from the 9-grid enum (index = row*3 + col): left/top=0, mid=0.5, right/bottom=1.
float fracX(AnchorPoint a) {
    int col = static_cast<int>(a) % 3;
    return col * 0.5f;
}
float fracY(AnchorPoint a) {
    int row = static_cast<int>(a) / 3;
    return row * 0.5f;
}

struct Node {
    UIControl* ctrl;
    int parent;                 // -1 for root
    std::vector<int> kids;      // child node indices, in order
    int order = 0;              // index among parent's children
};

// The fixpoint solver. One Var per (node, axis); each is computed once its dependencies
// are satisfied. compute*() return nullopt when a needed dependency isn't solved yet.
struct Solver {
    std::vector<Node> nodes;
    std::vector<float> value;   // [node*4 + axis]
    std::vector<char> done;     // [node*4 + axis]
    float screenW = 0, screenH = 0;
    const IFont* font = nullptr;    // when set, label leaves size to their measured text
    const Localizer* loc = nullptr; // localization for that measurement (matches the draw path)
    size_t sweeps = 0;          // passes over the tree (LayoutStats::sweeps)

    int idx(int n, int ax) const { return n * 4 + ax; }
    std::optional<float> dep(int n, int ax) const {
        int i = idx(n, ax);
        return done[i] ? std::optional<float>(value[i]) : std::nullopt;
    }

    const LayoutComponent& lay(int n) const { return nodes[n].ctrl->layout; }
    bool isStack(int n) const { return nodes[n].ctrl->stack.has_value(); }
    // A hidden control takes no room in its stack panel's flow: it neither pushes the following items
    // down nor eats into a `fill` sibling's remainder (e.g. the profile's Settings page fills the
    // space its hidden sibling tab pages would otherwise claim).
    bool collapsed(int n) const { return !nodes[n].ctrl->common.visible; }
    // A stack item authored 0 across the flow (a vertical stack's [0, 34] quantity button row) spans
    // the stack's cross extent — on device the recipe sheet's +/- buttons are as wide as the slot
    // beside them. Such items don't count toward the stack's own %c / %cm across.
    bool spansStackCross(int n, bool widthAxis) const {
        const int p = nodes[n].parent;
        if (p < 0 || !isStack(p) || stackAxisIsX(p) == widthAxis) return false;
        const LayoutDim& d = widthAxis ? lay(n).size.x : lay(n).size.y;
        return d.unit == DimUnit::Pixels && d.value == 0.0f && d.addPixels == 0.0f;
    }
    bool stackAxisIsX(int n) const {
        return nodes[n].ctrl->stack && nodes[n].ctrl->stack->orientation == Orientation::Horizontal;
    }
    bool isGrid(int n) const {
        const ControlType t = nodes[n].ctrl->type;
        return (t == ControlType::Grid || t == ControlType::Graph) && !nodes[n].kids.empty();
    }
    // Columns of a grid: its explicit grid_dimensions[0], else as many of the (uniform) item width as
    // fit across the grid. Returns nullopt while a needed extent is still unsolved.
    // A grid's column count fixed by its authored grid_dimensions or, failing that, by the [cols, rows]
    // value bound under its grid_dimension_binding (the crafting recipe grid: "#recipes"). 0 = none.
    int fixedGridCols(int p) const {
        const auto& gc = nodes[p].ctrl->grid;
        if (!gc) return 0;
        if (gc->gridDimensions) return std::max(1, (*gc->gridDimensions)[0]);
        if (!gc->gridDimensionBinding.empty())
            if (const PropertyBag::Value* v = nodes[p].ctrl->bag.get(gc->gridDimensionBinding);
                v && v->is_array() && !v->empty() && (*v)[0].is_number())
                return std::max(1, (*v)[0].get<int>());
        return 0;
    }
    // The fixed row count from a bound [cols, rows] grid dimension (0 = none).
    int fixedGridRows(int p) const {
        const auto& gc = nodes[p].ctrl->grid;
        if (!gc) return 0;
        if (gc->gridDimensions) return std::max(1, (*gc->gridDimensions)[1]);
        if (!gc->gridDimensionBinding.empty())
            if (const PropertyBag::Value* v = nodes[p].ctrl->bag.get(gc->gridDimensionBinding);
                v && v->is_array() && v->size() >= 2 && (*v)[1].is_number())
                return std::max(1, (*v)[1].get<int>());
        return 0;
    }
    std::optional<int> gridCols(int p) {
        if (int fixed = fixedGridCols(p)) return fixed;
        auto pw = dep(p, AX_W);
        auto iw = dep(nodes[p].kids.front(), AX_W);
        if (!pw || !iw) return std::nullopt;
        if (*iw <= 0.0f) return 1;
        // grid_rescaling_type "horizontal" rescales the cells to fill the width, so the column count
        // rounds to the nearest fit (two 185px store offers across a 367px phone panel) instead of
        // flooring.
        if (rescalesHorizontally(p)) return std::max(1, static_cast<int>(*pw / *iw + 0.5f));
        return std::max(1, static_cast<int>(*pw / *iw));
    }
    bool rescalesHorizontally(int p) const {
        const auto& gc = nodes[p].ctrl->grid;
        return gc && gc->gridRescalingType == "horizontal";
    }
    const LayoutDim& sizeDim(int n, bool w) const { return w ? lay(n).size.x : lay(n).size.y; }
    const LayoutDim& offsetDim(int n, bool x) const { return x ? lay(n).offset.x : lay(n).offset.y; }

    // Resolve a size/offset dimension given the references it may need. Returns nullopt if
    // a needed dependency isn't solved. `parentAxis` is the 100% reference (parent W or H);
    // self W/H used for %x/%y; content for %c/%cm.
    std::optional<float> resolveDim(int n, const LayoutDim& d, bool widthAxis, std::optional<float> parentAxis) {
        float r;
        switch (d.unit) {
        case DimUnit::Pixels: r = d.value; break;
        case DimUnit::PercentParent: {
            if (!parentAxis) return std::nullopt;
            r = *parentAxis * d.value / 100.0f;
            break;
        }
        case DimUnit::PercentContent:
        case DimUnit::PercentContentMax: {
            auto c = contentExtent(n, widthAxis, d.unit == DimUnit::PercentContent);
            if (!c) return std::nullopt;
            r = *c * d.value / 100.0f;
            break;
        }
        case DimUnit::PercentSiblingMax: { // % of the largest visible sibling (siblings sized so skipped)
            float m = 0.0f;
            if (const int p = nodes[n].parent; p >= 0)
                for (int k : nodes[p].kids) {
                    if (k == n || collapsed(k) || sizeDim(k, widthAxis).unit == DimUnit::PercentSiblingMax) continue;
                    auto s = dep(k, widthAxis ? AX_W : AX_H);
                    if (!s) return std::nullopt;
                    m = std::max(m, *s);
                }
            r = m * d.value / 100.0f;
            break;
        }
        case DimUnit::PercentX: { // % of own width
            if (widthAxis) return 0.0f;        // width-as-%-of-own-width is degenerate
            auto wv = dep(n, AX_W);
            if (!wv) return std::nullopt;
            r = *wv * d.value / 100.0f;
            break;
        }
        case DimUnit::PercentY: { // % of own height
            if (!widthAxis) return 0.0f;       // height-as-%-of-own-height is degenerate
            auto hv = dep(n, AX_H);
            if (!hv) return std::nullopt;
            r = *hv * d.value / 100.0f;
            break;
        }
        default: r = 0.0f; break; // Fill/Default handled by caller
        }
        return r + d.addPixels;
    }

    // The width a label word-wraps at: a `default` width sizes
    // to the text, so it doesn't wrap (32767) unless max_size caps it; any other width wraps at the
    // label's own width. A max_size width lowers it, a min_size width raises it. nullopt while a
    // needed extent is unsolved.
    std::optional<float> labelWrapWidth(int n) {
        const LayoutComponent& l = lay(n);
        float w = kNoWrapWidth;
        if (l.size.x.unit != DimUnit::Default) {
            auto v = dep(n, AX_W);
            if (!v) return std::nullopt;
            w = *v;
        }
        const int p = nodes[n].parent;
        std::optional<float> parentW = p < 0 ? std::optional<float>(screenW) : dep(p, AX_W);
        if (l.maxSize.x.unit != DimUnit::Default) {
            auto mx = resolveDim(n, l.maxSize.x, true, parentW);
            if (!mx) return std::nullopt;
            if (*mx > 0.0f) w = std::min(w, *mx);
        }
        if (l.minSize.x.unit != DimUnit::Default) {
            auto mn = resolveDim(n, l.minSize.x, true, parentW);
            if (!mn) return std::nullopt;
            if (*mn > 0.0f) w = std::max(w, *mn);
        }
        return w;
    }

    // Content extent of a control along an axis (for %c / default sizing).
    // `sumChildren` (the "%c" unit) totals the children on a plain panel — "%cm" is the largest child —
    // so a boxed_icon_label's box (["100%c + 20px", "100%cm + 12px"]) is wide enough for its icon AND
    // its text side by side, as on device. A stack always totals along its flow and takes the largest
    // across; a grid uses its cell layout.
    std::optional<float> contentExtent(int n, bool widthAxis, bool sumChildren = false) {
        const Node& nd = nodes[n];
        if (nd.kids.empty()) return 0.0f; // leaf intrinsic size unknown without a font
        // A grid lays its uniform cells out at column×itemW / row×itemH (see computePos). Its content
        // extent is therefore cols×itemW across and rows×itemH down — NOT the max child (one cell),
        // which is what the generic path below would return. Without this a grid's `100%c` parent (e.g.
        // the inventory's background panel) collapses to a single row, so the panel frames only the top
        // row while the rest of the grid spills past it.
        if (isGrid(n)) {
            auto cols = gridCols(n);
            if (!cols) return std::nullopt;
            auto cell = dep(nd.kids.front(), widthAxis ? AX_W : AX_H);
            if (!cell) return std::nullopt;
            // (A windowed grid is as long as its entries, built or not.)
            const int entries = nd.ctrl->grid ? nd.ctrl->grid->entryCount : -1;
            const int count = entries >= 0 ? entries : static_cast<int>(nd.kids.size());
            const int c = std::max(1, *cols);
            // A fixed column count is the grid's width even when the last row is short (the recipe
            // grid stays left-aligned with 3 items, as on device); a derived one fits the items.
            if (widthAxis) return (fixedGridCols(n) > 0 ? c : std::min(count, c)) * *cell;
            const int rows = (count + c - 1) / c;
            return rows * *cell;
        }
        // A stack totals along its flow; "%c" totals across too (an activity-log row's top line is
        // icon + text + background tall, which is what puts its reward strip, offset -110 below it, in
        // the row as on device).
        const bool crossSum = isStack(n) && stackAxisIsX(n) != widthAxis && sumChildren;
        const bool sumAxis = isStack(n) ? (stackAxisIsX(n) == widthAxis || sumChildren) : sumChildren;
        float acc = 0.0f;
        for (int k : nd.kids) {
            // Summing across a stack, items sized relative to the stack (%, fill, default) don't
            // count: they follow the stack rather than define it.
            if (crossSum) {
                const DimUnit u = sizeDim(k, widthAxis).unit;
                const bool measures = nodes[k].ctrl->type == ControlType::Label || isStack(k) || isGrid(k);
                if (u == DimUnit::PercentParent || u == DimUnit::Fill || (u == DimUnit::Default && !measures)) continue;
            }
            if (sumAxis && collapsed(k)) continue;
            if ((!sumAxis || crossSum) && spansStackCross(k, widthAxis)) continue;
            auto s = dep(k, widthAxis ? AX_W : AX_H);
            if (!s) return std::nullopt;
            if (sumAxis) acc += *s;
            else acc = std::max(acc, *s);
        }
        return acc;
    }

    // Every child sizes relative to `n` on this axis (percent of parent / fill), so `n` can't be
    // measured from its content.
    bool allKidsRelative(int n, bool widthAxis) {
        if (nodes[n].kids.empty()) return false;
        for (int k : nodes[n].kids) {
            const DimUnit u = sizeDim(k, widthAxis).unit;
            if (u != DimUnit::PercentParent && u != DimUnit::Fill) return false;
        }
        return true;
    }

    // Width/Height.
    std::optional<float> computeSize(int n, bool widthAxis) {
        const int ax = widthAxis ? AX_W : AX_H;
        const LayoutDim& d = sizeDim(n, widthAxis);
        const int p = nodes[n].parent;
        std::optional<float> parentAxis = p < 0 ? std::optional<float>(widthAxis ? screenW : screenH) : dep(p, ax);

        std::optional<float> base;
        if (spansStackCross(n, widthAxis)) {
            if (!parentAxis) return std::nullopt;
            base = parentAxis;
        } else if (d.unit == DimUnit::Fill) {
            base = computeFill(n, widthAxis);
        } else if (d.unit == DimUnit::Default) {
            // An unspecified (`default`) size fills the parent box on this axis — the Bedrock
            // default (a control with no `size` occupies its parent; e.g. every plain white backdrop
            // background/scrim, and the nav bar's per-button `background@white`, relies on this).
            // EXCEPTIONS keep "natural/content" sizing: (1) a stack's flow axis (self or parent),
            // which measures the items; (2) a label, whose intrinsic size is its text, so it is left
            // to content-size (0 here) and positioned by anchor rather than stretched to the parent.
            const bool selfStackFlow = isStack(n) && stackAxisIsX(n) == widthAxis;
            const bool parentStackFlow = p >= 0 && isStack(p) && stackAxisIsX(p) == widthAxis;
            const bool textIntrinsic = nodes[n].ctrl->type == ControlType::Label;
            if (widthAxis && p >= 0 && isGrid(p) && fixedGridCols(p) > 0 && sizeDim(p, true).unit != DimUnit::Default) {
                // A `default`-width grid item takes one column of an explicitly sized grid, as `fill`
                // does (the skin picker's skins_grid_item: ["default", 133] across a 4-column grid).
                // Not under a default-width grid, which sizes to its cells — that would be circular.
                if (!parentAxis) return std::nullopt;
                base = *parentAxis / static_cast<float>(fixedGridCols(p));
            } else if (isGrid(n) && (fixedGridCols(n) > 0 || nodes[n].kids.empty() || !widthAxis)) {
                // A grid with a known column count sizes to its cells (cols × item, rows × item); an
                // empty one is 0 (not its parent's size: a "100%c" parent would wait on it forever —
                // the journal details' stats grid with no stats). Down, a grid whose columns follow its
                // width (grid_rescaling_type horizontal: the recipe book) is as tall as its rows.
                base = contentExtent(n, widthAxis);
            } else if (!selfStackFlow && !parentStackFlow && !textIntrinsic) {
                // Fills the parent box: wait for the parent's extent rather than collapsing to 0 —
                // a `fill`-width parent (e.g. a nav button) is solved only after its stack shares out
                // space, so returning nullopt here lets the fixpoint retry once the parent is known.
                if (!parentAxis) return std::nullopt;
                base = parentAxis;
            } else if (parentStackFlow && !selfStackFlow && !textIntrinsic && !nodes[n].ctrl->props.contains("size") &&
                       (nodes[n].kids.size() == 1 || allKidsRelative(n, widthAxis))) {
                // A size-less single-child wrapper item in a stack (common.scrolling_panel: a panel
                // wrapping its scroll view, whose own size is a percentage of it) is 100% of the stack
                // like any default-sized panel, clamped to what its siblings leave — measuring its
                // content instead would be circular (0). E.g. the profile Activity Log scroller — and any
                // size-less item whose children all size relative to it (the home sidebar's challenge
                // tab: a column of "100%"-wide title + progress bar).
                if (!parentAxis) return std::nullopt;
                float used = 0.0f;
                for (int sib : nodes[p].kids) {
                    if (sib == n || collapsed(sib)) continue;
                    if (sizeDim(sib, widthAxis).unit == DimUnit::Fill) continue;
                    auto sz = dep(sib, ax);
                    if (!sz) return std::nullopt;
                    used += *sz;
                }
                base = std::max(0.0f, *parentAxis - used);
            } else if (textIntrinsic && font && nodes[n].ctrl->text) {
                // A label's intrinsic size IS its text: measure it (width/height in px) so anchoring
                // and alignment are correct (e.g. a bottom-right stack count lands in the slot corner,
                // not spilling out from a 0-size box). Without a font we fall back to 0 (old behavior).
                // Wrapped at the label's wrap width, so a fixed/percent-width label grows taller line
                // by line (the pervasive ["100%", "default"] body text).
                auto wrap = labelWrapWidth(n);
                if (!wrap) return std::nullopt;
                Vec2 m = measureLabel(*nodes[n].ctrl, *font, loc, *wrap);
                base = widthAxis ? m.x : m.y;
            } else {
                base = contentExtent(n, widthAxis);
            }
        } else {
            base = resolveDim(n, d, widthAxis, parentAxis);
            // On a stack's FLOW axis, a percent child cannot exceed the space its fixed siblings
            // leave — the engine reserves room for a trailing `fill` pad + fixed controls (e.g. the
            // header's label is "100%" width yet the close "X" still sits at the right edge). Clamp a
            // `PercentParent` to the remaining space (parent − Σ non-fill siblings); values that
            // already fit are unchanged, so only overflowing stacks are affected.
            if (base && d.unit == DimUnit::PercentParent && p >= 0 && isStack(p) && stackAxisIsX(p) == widthAxis &&
                parentAxis) {
                float used = 0.0f;
                for (int sib : nodes[p].kids) {
                    if (sib == n || collapsed(sib)) continue;
                    const LayoutDim& sd = sizeDim(sib, widthAxis);
                    if (sd.unit == DimUnit::Fill) continue; // fills take leftover
                    // Another percent sibling counts at its own percent (unclamped): asking for its
                    // clamped size would wait on this one — a cycle that left both unsolved (the
                    // profile Appearance tab's 60% character view over its 40% preset grid; the death
                    // screen's 10% / 20% label rows).
                    auto s = sd.unit == DimUnit::PercentParent ? resolveDim(sib, sd, widthAxis, parentAxis)
                                                               : dep(sib, widthAxis ? AX_W : AX_H);
                    if (!s) return std::nullopt;
                    used += *s;
                }
                float remaining = std::max(0.0f, *parentAxis - used);
                if (*base > remaining) base = remaining;
            }
        }
        if (!base) return std::nullopt;

        // Clamp by min/max size (the engine's min/max rules). A resolved bound <= 0 is "no
        // limit" on that axis, as in labelWrapWidth: the packs write `max_size: [320, 0]` (boxed_icon_
        // label's $label_text_max_size) to cap only the width, and on device that label keeps its full
        // text height — clamping to 0 collapsed the profile gamer-tag box and spilled the name out.
        float v = *base;
        const LayoutDim& mn = widthAxis ? lay(n).minSize.x : lay(n).minSize.y;
        const LayoutDim& mx = widthAxis ? lay(n).maxSize.x : lay(n).maxSize.y;
        if (mn.unit != DimUnit::Default) {
            auto mv = resolveDim(n, mn, widthAxis, parentAxis);
            if (!mv) return std::nullopt;
            if (*mv > 0.0f) v = std::max(v, *mv);
        }
        if (mx.unit != DimUnit::Default) {
            auto xv = resolveDim(n, mx, widthAxis, parentAxis);
            if (!xv) return std::nullopt;
            if (*xv > 0.0f) v = std::min(v, *xv);
        }
        return v;
    }

    // `fill`: remaining space along a stack panel's flow axis (split among fill siblings),
    // else fill the parent on that axis.
    std::optional<float> computeFill(int n, bool widthAxis) {
        const int p = nodes[n].parent;
        std::optional<float> parentAxis =
            p < 0 ? std::optional<float>(widthAxis ? screenW : screenH) : dep(p, widthAxis ? AX_W : AX_H);
        if (!parentAxis) return std::nullopt;
        if (p >= 0 && isGrid(p)) {
            // A `fill` grid item takes one cell: the grid's extent over its fixed column / row count
            // (the profile XP bar's segment grid: [n, 1] fill-width items).
            const int cells = widthAxis ? fixedGridCols(p) : fixedGridRows(p);
            if (cells > 0) return *parentAxis / static_cast<float>(cells);
        }
        if (p >= 0 && isStack(p) && stackAxisIsX(p) == widthAxis) {
            // along the stack axis: remaining = parent - Σ(non-fill siblings), shared by fills
            float used = 0.0f;
            int fillCount = 0;
            for (int sib : nodes[p].kids) {
                if (collapsed(sib) && sib != n) continue;
                const LayoutDim& sd = sizeDim(sib, widthAxis);
                if (sd.unit == DimUnit::Fill) {
                    ++fillCount;
                    continue;
                }
                auto s = dep(sib, widthAxis ? AX_W : AX_H);
                if (!s) return std::nullopt;
                used += *s;
            }
            float remaining = *parentAxis - used;
            if (remaining < 0.0f) remaining = 0.0f;
            return fillCount > 0 ? remaining / fillCount : remaining;
        }
        return parentAxis; // fill parent on the non-stack (or non-stack-parent) axis
    }

    // X/Y position.
    std::optional<float> computePos(int n, bool xAxis) {
        const int p = nodes[n].parent;
        if (p < 0) return 0.0f; // root at origin
        const int posAx = xAxis ? AX_X : AX_Y;
        const int sizeAx = xAxis ? AX_W : AX_H;
        auto parentPos = dep(p, posAx);
        auto parentSize = dep(p, sizeAx);
        auto selfSize = dep(n, sizeAx);
        if (!parentPos || !parentSize || !selfSize) return std::nullopt;

        // offset along this axis (px or % of parent).
        const LayoutDim& od = offsetDim(n, xAxis);
        auto off = resolveDim(n, od, xAxis, parentSize);
        if (!off) return std::nullopt;

        if (isStack(p) && stackAxisIsX(p) == xAxis) {
            // Stack flow: an item after the first starts
            // where the previous one ends (addStackPanelItemPositionTerms: previous position + previous
            // size). In a new-layout stack every item then adds its own anchor and offset terms — the
            // anchors taken against itself on this axis, so equal ones cancel — and the items after it
            // inherit that shift through the chain: the activity log's reward strip (offset -110) rises
            // into its row. An old-layout stack adds neither (the persona stat tooltip's text, offset
            // -18, stays below its title).
            const bool newLayout = lay(p).useNewLayout;
            float cursor = 0.0f, lead = 0.0f;
            for (int sib : nodes[p].kids) {
                if (nodes[sib].order >= nodes[n].order) break;
                if (collapsed(sib)) continue;
                auto s = dep(sib, sizeAx);
                if (!s) return std::nullopt;
                cursor += *s;
                if (newLayout) {
                    auto so = resolveDim(sib, offsetDim(sib, xAxis), xAxis, parentSize);
                    if (!so) return std::nullopt;
                    const float from = xAxis ? fracX(lay(sib).anchorFrom) : fracY(lay(sib).anchorFrom);
                    const float to = xAxis ? fracX(lay(sib).anchorTo) : fracY(lay(sib).anchorTo);
                    lead += *so + (from - to) * *s;
                }
            }
            if (newLayout) {
                const float from = xAxis ? fracX(lay(n).anchorFrom) : fracY(lay(n).anchorFrom);
                const float to = xAxis ? fracX(lay(n).anchorTo) : fracY(lay(n).anchorTo);
                lead += *off + (from - to) * *selfSize;
            }
            return *parentPos + cursor + lead;
        }
        if (isGrid(p)) {
            // grid cell: place this item (its index among siblings) at column×itemW / row×itemH.
            auto cols = gridCols(p);
            if (!cols) return std::nullopt;
            // (A windowed grid's first child is the entry its window starts at.)
            const auto& grid = nodes[p].ctrl->grid;
            int idx = grid && grid->entryCount >= 0 ? grid->windowFirst : 0;
            for (int sib : nodes[p].kids) {
                if (sib == n) break;
                ++idx;
            }
            int cell = xAxis ? (idx % *cols) : (idx / *cols);
            // A horizontally rescaling grid spaces its columns across its width.
            const float step = (xAxis && rescalesHorizontally(p)) ? *parentSize / static_cast<float>(*cols) : *selfSize;
            return *parentPos + cell * step + *off;
        }
        if (isStack(p) && !lay(p).useNewLayout) {
            // Across an old-layout stack an item sits at the stack's start edge: no anchor terms
            // (the game sets its parent-relative position to 0
            // unless the stack uses the new layout) — the settings tab's "Language" title is left, and
            // the making hub's slot rows sit 7px left of centre, matching device capture 02 edge-for-edge.
            return *parentPos + *off;
        }
        float aFrom = xAxis ? fracX(lay(n).anchorFrom) : fracY(lay(n).anchorFrom);
        float aTo = xAxis ? fracX(lay(n).anchorTo) : fracY(lay(n).anchorTo);
        return *parentPos + aFrom * *parentSize - aTo * *selfSize + *off;
    }

    std::optional<float> compute(int n, int ax) {
        switch (ax) {
        case AX_W: return computeSize(n, true);
        case AX_H: return computeSize(n, false);
        case AX_X: return computePos(n, true);
        case AX_Y: return computePos(n, false);
        }
        return std::nullopt;
    }

    // A `default`-sized container whose extent cannot be computed because a child's size
    // depends back on it (a 100%/fill child of a `default` parent) forms a dependency cycle
    // our one-pass fixpoint can't close: the parent waits on its content, the child waits on
    // the parent. The engine resolves layout as one simultaneous constraint system,
    // where such a child pins the `default` parent to the parent-of-parent's extent. We
    // reproduce that fixed point: once the fixpoint stalls, give any still-unsolved `default`
    // width/height whose own parent's same axis IS solved the parent's extent (fill), then let
    // the fixpoint resume. Guarded to the stack *cross* axis — on a stack's flow axis `default`
    // genuinely means content, so it is left to measure. Fires only on a true stall, so real
    // content sizing (leaves, `%c`, stacks) and explicitly-sized trees are unaffected.
    bool breakDefaultStall() {
        bool any = false;
        for (int n = 1; n < static_cast<int>(nodes.size()); ++n)
            for (int ax = AX_W; ax <= AX_H; ++ax) {
                const int i = idx(n, ax);
                if (done[i]) continue;
                const bool widthAxis = (ax == AX_W);
                if (sizeDim(n, widthAxis).unit != DimUnit::Default) continue;
                const int p = nodes[n].parent;
                if (p < 0) continue;
                if (isStack(p) && stackAxisIsX(p) == widthAxis) continue; // flow axis: leave to measure
                const int pi = idx(p, ax);
                if (!done[pi]) continue;
                value[i] = value[pi]; // pinned to parent's extent (fill)
                done[i] = 1;
                any = true;
            }
        return any;
    }

    void solve() {
        const int total = static_cast<int>(nodes.size()) * 4;
        // Root override: fill the viewport.
        if (!nodes.empty()) {
            value[idx(0, AX_X)] = 0;
            value[idx(0, AX_Y)] = 0;
            value[idx(0, AX_W)] = screenW;
            value[idx(0, AX_H)] = screenH;
            for (int ax = 0; ax < 4; ++ax) done[idx(0, ax)] = 1;
        }
        // Iterative fixpoint: satisfy any variable whose deps are ready; repeat while progress.
        // When a sweep makes no progress, try to break a `default`-container cycle (above) and,
        // if that freed anything, keep going.
        bool progress = true;
        while (progress) {
            progress = false;
            ++sweeps;
            for (int n = 0; n < static_cast<int>(nodes.size()); ++n)
                for (int ax = 0; ax < 4; ++ax) {
                    int i = idx(n, ax);
                    if (done[i]) continue;
                    if (auto v = compute(n, ax)) {
                        value[i] = *v;
                        done[i] = 1;
                        progress = true;
                    }
                }
            if (!progress) progress = breakDefaultStall();
        }
        (void)total;
    }
};

void flatten(UIControl& c, int parent, Solver& s) {
    int me = static_cast<int>(s.nodes.size());
    s.nodes.push_back(Node{&c, parent, {}, parent < 0 ? 0 : static_cast<int>(s.nodes[parent].kids.size())});
    if (parent >= 0) s.nodes[parent].kids.push_back(me);
    // A factory control (type "factory", not a panel's "factory" property) makes its items as children
    // of its own parent: they lay out against the parent's box, after its other children, and the
    // factory's own size places nothing (the HUD's item_text_factory is [100, 10]; its items anchor to
    // the screen's bottom through the panel around it).
    const int itemParent = c.type == ControlType::Factory && parent >= 0 ? parent : me;
    for (auto& ch : c.children) flatten(ch, itemParent, s);
}

} // namespace

LayoutStats solveLayout(UIControl& root, float screenW, float screenH, const IFont* font, const Localizer* loc,
                        const LayoutInsets& insets) {
    // The root fills the safe area: solve at its size, then move every rect to its origin.
    Solver s;
    s.screenW = std::max(0.0f, screenW - insets.left - insets.right);
    s.screenH = std::max(0.0f, screenH - insets.top - insets.bottom);
    s.font = font;
    s.loc = loc;
    flatten(root, -1, s);
    s.value.assign(s.nodes.size() * 4, 0.0f);
    s.done.assign(s.nodes.size() * 4, 0);
    s.solve();

    LayoutStats stats;
    stats.controls = s.nodes.size();
    stats.sweeps = s.sweeps;
    for (int n = 0; n < static_cast<int>(s.nodes.size()); ++n) {
        bool all = s.done[s.idx(n, AX_X)] && s.done[s.idx(n, AX_Y)] && s.done[s.idx(n, AX_W)] && s.done[s.idx(n, AX_H)];
        UIControl& c = *s.nodes[n].ctrl;
        c.rect = {s.value[s.idx(n, AX_X)] + insets.left, s.value[s.idx(n, AX_Y)] + insets.top, s.value[s.idx(n, AX_W)],
                  s.value[s.idx(n, AX_H)], all};
        if (c.text) c.text->wrapWidth = s.labelWrapWidth(n).value_or(kNoWrapWidth); // for the draw path
        if (all) ++stats.solved;
        else ++stats.unsolved;
    }

    // screen_fill_{left,right,up,down}: pin the named edge(s) of the control's box to the viewport
    // edge, stretching the box to reach them (the opposite edge stays put; both on an axis → the
    // full viewport span). The engine folds this into the constraint solve; we apply it as a pass
    // over the solved rects, which is exact for its real uses — full-screen scrims and the edge-
    // anchored backdrop panels behind a navigation bar, all leaves with no children to drag.
    for (int n = 0; n < static_cast<int>(s.nodes.size()); ++n) {
        const LayoutComponent& l = s.nodes[n].ctrl->layout;
        if (!(l.screenFillLeft || l.screenFillRight || l.screenFillUp || l.screenFillDown)) continue;
        LayoutRect& r = s.nodes[n].ctrl->rect;
        if (!r.solved) continue;
        if (l.screenFillLeft && l.screenFillRight) {
            r.x = 0.0f;
            r.w = screenW;
        } else if (l.screenFillLeft) {
            r.w = r.x + r.w;
            r.x = 0.0f;
        } // left edge → 0
        else if (l.screenFillRight) {
            r.w = screenW - r.x;
        } // right edge → screenW
        if (l.screenFillUp && l.screenFillDown) {
            r.y = 0.0f;
            r.h = screenH;
        } else if (l.screenFillUp) {
            r.h = r.y + r.h;
            r.y = 0.0f;
        } // top edge → 0
        else if (l.screenFillDown) {
            r.h = screenH - r.y;
        } // bottom edge → screenH
        if (r.w < 0.0f) r.w = 0.0f;
        if (r.h < 0.0f) r.h = 0.0f;
    }
    return stats;
}

} // namespace brera
