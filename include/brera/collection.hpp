// Collection/grid expansion. A control with a `collection_name` displays that collection:
//   - a `grid` shows one instance of its `grid_item_template` per entry;
//   - a `factory` container (`"factory": {"control_name": …}`, typically a stack_panel sized by
//     #collection_length — the buildplate cards, the making-hub table slots) does the same with its
//     factory's control_name;
//   - otherwise its authored children that carry a `collection_index` are pinned to that entry (the
//     making hub's crafting = 0 / smelting = 1 rows of #crafting_type_list).
// The entry's "#name"->value data feeds the `collection`-type bindings inside each instance (ui_binding). The engine's
// GridComponent builds and recycles these child controls as the bound collection changes; here we do the offline-first
// equivalent: look the collection up on the screen controller, resolve + build the item template once,
// and clone it per entry (tagging each with its index and data). Grid cell POSITIONING is done by the
// layout solver (ui_layout isGrid/gridCols); this only produces the children.
#pragma once
#include "brera/control.hpp"

#include <map>
#include <string>
#include <utility>

namespace brera {

class UiResolver;
class ScreenController;

// Built item templates, keyed by (template name, the container's resolve scope). Resolving a template
// is the expensive part of an expansion and its result never changes, so a long-lived cache (one per
// client) makes re-opening a screen's lists cheap. Optional.
using TemplateCache = std::map<std::pair<std::string, const void*>, UIControl>;

// Expand every collection container in `root` (see above): (re)build grid/factory children to match
// `controller->getCollection(collection_name)` — one template instance per entry — and pin indexed
// children. The child subtree is rebuilt only when the entry COUNT changes (so steady-state frames
// don't churn the tree, keeping interaction pointers valid); each entry's data is refreshed every
// call. Containers whose controller supplies no such collection expand to zero items. Call once per
// frame before applyBindings (it needs the resolver to build the template).
void expandCollections(UIControl& root, UiResolver& resolver, ScreenController* controller,
                       TemplateCache* cache = nullptr);

} // namespace brera
