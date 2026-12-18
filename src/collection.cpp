#include "brera/collection.hpp"

#include "brera/factory.hpp"
#include "brera/resolver.hpp"
#include "brera/screen_controller.hpp"

#include <algorithm>
#include <cmath>

namespace brera {

namespace {

std::string propString(const UIControl& c, const char* key) {
    if (!c.props.is_object()) return {};
    auto it = c.props.find(key);
    return (it != c.props.end() && it->is_string()) ? it->get<std::string>() : std::string{};
}

// For a factory whose `control_ids` offers several templates (the store's section factory: promo /
// store_row / column_grid / …), the template an entry asks for by its "#control_id" value. "" when the
// container is not such a factory or the entry names no known id.
// A factory control ("type": "factory", as a screen's dialog spawner) has its control_ids on itself, and
// an entry may also name its template outright ("#control_name": a definition the game creates in it,
// as its modal popups).
std::string chosenTemplate(const UIControl& c, const PropertyBag* entry) {
    if (!entry || !c.props.is_object()) return {};
    if (c.type == ControlType::Factory)
        if (const PropertyBag::Value* n = entry->get("#control_name"); n && n->is_string())
            return n->get<std::string>();
    auto f = c.type == ControlType::Factory ? c.props.end() : c.props.find("factory");
    if (c.type != ControlType::Factory && (f == c.props.end() || !f->is_object())) return {};
    const nlohmann::json& holder = c.type == ControlType::Factory ? c.props : *f;
    auto ids = holder.find("control_ids");
    const PropertyBag::Value* want = entry->get("#control_id");
    if (ids == holder.end() || !ids->is_object() || !want || !want->is_string()) return {};
    auto t = ids->find(want->get<std::string>());
    if (t == ids->end() || !t->is_string()) return {};
    std::string name = t->get<std::string>();
    if (const size_t at = name.find('@'); at != std::string::npos) name.erase(0, at + 1); // "@ref" / "name@ref"
    return name;
}

// The item template a grid/factory instantiates per entry ("" if this is not one).
std::string itemTemplate(const UIControl& c) {
    if ((c.type == ControlType::Grid || c.type == ControlType::Graph) && c.grid) return c.grid->gridItemTemplate;
    if (c.props.is_object()) {
        auto f = c.props.find("factory");
        if (f != c.props.end() && f->is_object()) {
            auto n = f->find("control_name");
            if (n != f->end() && n->is_string()) return n->get<std::string>();
            // `control_ids` maps ids the controller picks per item to templates; with one entry (the
            // {"tab": "@shop.tab_button"}) every item uses it.
            auto ids = f->find("control_ids");
            if (ids != f->end() && ids->is_object() && ids->size() == 1 && ids->begin()->is_string()) {
                std::string t = ids->begin()->get<std::string>();
                if (const size_t at = t.find('@'); at != std::string::npos) t.erase(0, at + 1); // "@ref" / "name@ref"
                return t;
            }
        }
    }
    return {};
}

const UIControl& builtTemplate(const UIControl& c, const std::string& name, UiResolver& r, TemplateCache* cache,
                               UIControl& scratch) {
    auto build = [&] { return buildControl(c.templateScope ? r.resolve(name, *c.templateScope) : r.resolve(name)); };
    if (!cache) return scratch = build();
    auto key = std::make_pair(name, static_cast<const void*>(c.templateScope.get()));
    auto it = cache->find(key);
    if (it == cache->end()) it = cache->emplace(key, build()).first;
    return it->second;
}

// A collection nested in the enclosing entry: the entry's value under the collection name is a JSON
// array of objects (one per inner item) — e.g. each journal category carries its own #item_collection.
bool nestedCollection(const PropertyBag* outer, const std::string& name, Collection& out) {
    if (!outer) return false;
    const PropertyBag::Value* v = outer->get(name);
    if (!v || !v->is_array()) return false;
    out.clear();
    for (const auto& e : *v) {
        PropertyBag bag;
        if (e.is_object())
            for (auto it = e.begin(); it != e.end(); ++it) bag.set(it.key(), *it);
        out.push_back(std::move(bag));
    }
    return true;
}

// A factory entry's variables ("$actionbar_text" in its bag — what the game hands a factory when it
// creates the control) fill the labels whose text is that variable.
void applyFactoryVariables(UIControl& c, const PropertyBag& item) {
    if (c.text) {
        if (c.text->variable.empty() && c.text->text.size() > 1 && c.text->text[0] == '$')
            c.text->variable = c.text->text;
        if (!c.text->variable.empty())
            if (const PropertyBag::Value* v = item.get(c.text->variable); v && v->is_string())
                c.text->text = v->get<std::string>();
    }
    for (UIControl& ch : c.children) applyFactoryVariables(ch, item);
}

// A graph's connection template, built once (in the graph's scope, like its items).
void buildConnectionTemplate(UIControl& c, UiResolver& r) {
    if (c.type != ControlType::Graph || !c.grid || c.grid->connection || c.grid->connectionTemplate.empty()) return;

    const std::string& name = c.grid->connectionTemplate;
    c.grid->connection = std::make_shared<const UIControl>(
        buildControl(c.templateScope ? r.resolve(name, *c.templateScope) : r.resolve(name)));
}

// The collection a control expands over ("" if none): the one its grid or `collection_name` names,
// else one the controller publishes for a factory.
std::string collectionNameOf(const UIControl& c, ScreenController* ctrl) {
    std::string collection = c.grid ? c.grid->collectionName : propString(c, "collection_name");
    if (!collection.empty() || !ctrl || !c.props.is_object()) return collection;

    // A factory the game fills itself (the HUD's chat_item_factory: one item per message) names no
    // collection; the controller may publish its items under the factory's name.
    auto factory = c.props.find("factory");
    if (factory != c.props.end() && factory->is_object() && factory->contains("name") &&
        (*factory)["name"].is_string()) {
        const std::string name = (*factory)["name"].get<std::string>();
        if (ctrl->getCollection(name)) collection = name;
    }

    // A factory control: under its own name (the server form screen's server_form_factory).
    if (collection.empty() && c.type == ControlType::Factory && ctrl->getCollection(c.name)) collection = c.name;
    return collection;
}

// How many of `items` the control shows: all of them, up to the grid's maximum or a factory's bound
// #collection_length.
size_t shownEntryCount(const UIControl& c, const Collection* items) {
    size_t count = items ? items->size() : 0;
    if (c.grid && c.grid->maximumGridItems >= 0) count = std::min(count, static_cast<size_t>(c.grid->maximumGridItems));

    // A bound #collection_length caps the entries a factory makes (a server pack's button rows
    // of entries [min, max): #length = $max_item_index). It is last frame's binding result.
    if (!c.grid)
        if (const PropertyBag::Value* length = c.bag.get("#collection_length"); length && length->is_number())
            count = std::min(count, static_cast<size_t>(std::max(0, length->get<int>())));
    return count;
}

// An entry's "#factory_key" (-1: none).
int64_t factoryKeyOf(const PropertyBag& entry) {
    const PropertyBag::Value* key = entry.get("#factory_key");
    return key && key->is_number_integer() ? key->get<int64_t>() : -1;
}

// Keyed entries ("#factory_key": a factory the game fills per event, as the HUD's chat lines): every
// entry of a factory's collection carries a key.
bool hasKeyedEntries(const UIControl& c, const Collection* items) {
    return !c.grid && items && !items->empty() &&
           std::all_of(items->begin(), items->end(), [](const PropertyBag& entry) { return factoryKeyOf(entry) >= 0; });
}

// Keyed entries: each item lives from its entry's arrival until its own animation destroys it
// (destroy_at_end) or the entry leaves, as the game's factory adds a control per message instead of
// rebuilding them all — so the items' animations play through. An entry's "name" names its item
// (which the items' destroy_at_end then finds); "#control_id" picks its template.
void syncKeyedChildren(UIControl& c, const Collection& entries, size_t count, const std::string& defaultTemplate,
                       UiResolver& r, TemplateCache* cache) {
    // Forget destroyed keys whose entries have left.
    std::erase_if(c.destroyedKeys, [&](int64_t key) {
        return std::none_of(entries.begin(), entries.end(),
                            [&](const PropertyBag& entry) { return factoryKeyOf(entry) == key; });
    });
    auto isLive = [&](size_t i) {
        return std::find(c.destroyedKeys.begin(), c.destroyedKeys.end(), factoryKeyOf(entries[i])) ==
               c.destroyedKeys.end();
    };

    // Unchanged (the same keys in order): leave the tree as it is.
    bool isUnchanged = true;
    size_t childIndex = 0;
    for (size_t i = 0; i < count && isUnchanged; ++i) {
        if (!isLive(i)) continue;
        isUnchanged = childIndex < c.children.size() && c.children[childIndex++].factoryKey == factoryKeyOf(entries[i]);
    }
    isUnchanged = isUnchanged && childIndex == c.children.size();

    if (!isUnchanged) {
        std::vector<UIControl> next;
        for (size_t i = 0; i < count; ++i) {
            if (!isLive(i)) continue;
            const int64_t key = factoryKeyOf(entries[i]);
            auto existing = std::find_if(c.children.begin(), c.children.end(),
                                         [&](const UIControl& child) { return child.factoryKey == key; });
            if (existing != c.children.end()) {
                next.push_back(std::move(*existing));
            } else {
                std::string templateName = chosenTemplate(c, &entries[i]);
                if (templateName.empty()) templateName = defaultTemplate;
                UIControl scratch;
                next.push_back(builtTemplate(c, templateName, r, cache, scratch));
                next.back().factoryTemplate = templateName;
                next.back().factoryKey = key;
                if (const PropertyBag::Value* name = entries[i].get("name"); name && name->is_string())
                    next.back().name = name->get<std::string>();
            }
            next.back().collectionIndex = static_cast<int>(i);
        }
        c.children = std::move(next);
    }

    for (UIControl& child : c.children) {
        child.collectionItem = entries[static_cast<size_t>(child.collectionIndex)];
        applyFactoryVariables(child, child.collectionItem);
    }
}

// One instance of the item template per entry. The instances are rebuilt only when the count
// changed (a steady collection leaves the tree — and any interaction pointers into it —
// untouched); with per-entry templates each instance remembers its template in `factoryTemplate`,
// so a changed choice rebuilds too.
void syncCountedChildren(UIControl& c, const Collection* items, size_t count, bool perEntry,
                         const std::string& defaultTemplate, UiResolver& r, TemplateCache* cache) {
    bool alreadyExpanded = c.children.size() == count && (count == 0 || c.children.front().collectionIndex == 0);
    if (alreadyExpanded && perEntry)
        for (size_t i = 0; i < count; ++i)
            alreadyExpanded = alreadyExpanded && c.children[i].factoryTemplate == chosenTemplate(c, &(*items)[i]);

    if (!alreadyExpanded) {
        c.children.clear();
        c.children.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            const std::string templateName = perEntry ? chosenTemplate(c, &(*items)[i]) : defaultTemplate;
            if (templateName.empty()) continue;
            UIControl scratch;
            UIControl item = builtTemplate(c, templateName, r, cache, scratch); // clone per entry
            item.collectionIndex = static_cast<int>(i);
            item.factoryTemplate = templateName;
            c.children.push_back(std::move(item));
        }
    }

    // Refresh each entry's data every frame (cheap; lets live data update without a rebuild).
    if (!items) return;
    for (size_t i = 0; i < count && i < c.children.size(); ++i) {
        c.children[i].collectionItem = (*items)[i];
        applyFactoryVariables(c.children[i], (*items)[i]);
    }
}

// The entry an authored child of a grid stands for by its `grid_position` (column, row): the grid's
// cells count along each row. -1 when it has none.
int gridPositionIndex(const UIControl& grid, const UIControl& child) {
    if (!grid.grid || !grid.grid->gridDimensions) return -1;
    auto position = child.props.find("grid_position");
    const bool isPair = position != child.props.end() && position->is_array() && position->size() == 2 &&
                        (*position)[0].is_number() && (*position)[1].is_number();
    if (!isPair) return -1;

    const int column = static_cast<int>(std::lround((*position)[0].get<double>()));
    const int row = static_cast<int>(std::lround((*position)[1].get<double>()));
    return row * (*grid.grid->gridDimensions)[0] + column;
}

// A grid this long is windowed: only the entries near what shows have controls.
constexpr size_t kWindowedFromEntries = 128;
// The entries built before a layout has said what is in view.
constexpr int kFirstWindowEntries = 96;

// A long grid's children: an instance for each entry of the wanted window, the ones already built
// kept (so a scroll builds only the rows that come into view), each showing its entry's data.
void syncWindowedChildren(UIControl& c, const Collection& items, size_t count, const std::string& templateName,
                          UiResolver& r, TemplateCache* cache) {
    GridComponent& grid = *c.grid;
    const int total = static_cast<int>(count);
    const int wanted = grid.wantedCount < 0 ? kFirstWindowEntries : grid.wantedCount;
    const int first = std::clamp(grid.wantedFirst, 0, std::max(0, total - 1));
    const int last = std::min(total, first + wanted);

    const bool isSameWindow = static_cast<int>(c.children.size()) == last - first &&
                              (c.children.empty() || c.children.front().collectionIndex == first);
    if (!isSameWindow) {
        std::vector<UIControl> next;
        next.reserve(static_cast<size_t>(last - first));
        for (int i = first; i < last; ++i) {
            auto built = std::find_if(c.children.begin(), c.children.end(),
                                      [i](const UIControl& child) { return child.collectionIndex == i; });
            if (built != c.children.end()) {
                next.push_back(std::move(*built));
                continue;
            }
            UIControl scratch;
            next.push_back(builtTemplate(c, templateName, r, cache, scratch));
            next.back().collectionIndex = i;
            next.back().factoryTemplate = templateName;
        }
        c.children = std::move(next);
    }
    grid.entryCount = total;
    grid.windowFirst = first;

    for (UIControl& child : c.children) {
        const PropertyBag& entry = items[static_cast<size_t>(child.collectionIndex)];
        child.collectionItem = entry;
        applyFactoryVariables(child, entry);
    }
}

// Authored children pinned to an entry by `collection_index`, or by their place in a grid, read that
// entry's data.
void pinAuthoredChildren(UIControl& c, const Collection* items) {
    for (UIControl& child : c.children) {
        if (!child.props.is_object()) continue;
        auto index = child.props.find("collection_index");
        // (An index from a variable expression, "$sell_slot": "($sell_row_start + 1)", is a float.)
        const bool hasIndex = index != child.props.end() && index->is_number();
        const int pinned = hasIndex ? static_cast<int>(std::lround(index->get<double>())) : gridPositionIndex(c, child);
        if (pinned < 0) continue;

        child.collectionIndex = pinned;
        const bool isInRange =
            items && child.collectionIndex >= 0 && static_cast<size_t>(child.collectionIndex) < items->size();
        child.collectionItem = isInRange ? (*items)[static_cast<size_t>(child.collectionIndex)] : PropertyBag{};
    }
}

// Expands a control over its collection: instances of its item template, or — with no template —
// its authored children pinned to entries.
void expandOverCollection(UIControl& c, const std::string& collection, const PropertyBag* enclosingEntry, UiResolver& r,
                          ScreenController* ctrl, TemplateCache* cache, bool isScrolled) {
    // An inner collection comes from the enclosing entry; otherwise from the screen controller.
    Collection nested;
    const Collection* items = nestedCollection(enclosingEntry, collection, nested) ? &nested
                              : ctrl                                               ? ctrl->getCollection(collection)
                                                                                   : nullptr;

    std::string templateName = itemTemplate(c);
    const bool perEntry = items && !items->empty() && !chosenTemplate(c, &items->front()).empty();
    if (perEntry) templateName = chosenTemplate(c, &items->front());
    if (templateName.empty()) {
        pinAuthoredChildren(c, items);
        return;
    }

    const size_t count = shownEntryCount(c, items);
    if (hasKeyedEntries(c, items)) {
        syncKeyedChildren(c, *items, count, templateName, r, cache);
        return;
    }

    if (!c.destroyedKeys.empty()) c.destroyedKeys.clear();
    const bool isWindowed = isScrolled && c.grid && items && !perEntry && count >= kWindowedFromEntries;
    if (isWindowed) {
        syncWindowedChildren(c, *items, count, templateName, r, cache);
        return;
    }
    if (c.grid) {
        c.grid->entryCount = -1;
        c.grid->windowFirst = 0;
    }
    syncCountedChildren(c, items, count, perEntry, templateName, r, cache);
}

// A factory with no collection makes #collection_length plain instances (bound, e.g. the level
// reward card's empty reward cells: #per_level_empty_rewards_list_size). The count is last frame's
// binding result — bindings run after expansion — so it settles one frame later.
void fillUncollectedFactory(UIControl& c, const std::string& templateName, UiResolver& r, TemplateCache* cache) {
    const PropertyBag::Value* length = c.bag.get("#collection_length");
    const size_t count = (length && length->is_number()) ? static_cast<size_t>(std::max(0, length->get<int>())) : 0;
    if (c.children.size() == count) return;

    c.children.clear();
    UIControl scratch;
    const UIControl& instance = count ? builtTemplate(c, templateName, r, cache, scratch) : scratch;
    for (size_t i = 0; i < count; ++i) c.children.push_back(instance);
}

// `isScrolled`: the control lies in a scroll view (a long grid there is windowed).
void expand(UIControl& c, UiResolver& r, ScreenController* ctrl, TemplateCache* cache, const PropertyBag* outer,
            bool isScrolled) {
    const PropertyBag* enclosingEntry = c.collectionIndex >= 0 ? &c.collectionItem : outer;
    buildConnectionTemplate(c, r);
    isScrolled = isScrolled || c.scroll.has_value();

    const std::string collection = collectionNameOf(c, ctrl);
    if (!collection.empty()) {
        expandOverCollection(c, collection, enclosingEntry, r, ctrl, cache, isScrolled);
    } else if (const std::string templateName = itemTemplate(c);
               !templateName.empty() && c.bag.has("#collection_length")) {
        fillUncollectedFactory(c, templateName, r, cache);
    }

    for (UIControl& child : c.children) expand(child, r, ctrl, cache, enclosingEntry, isScrolled);
}

} // namespace

void expandCollections(UIControl& root, UiResolver& resolver, ScreenController* controller, TemplateCache* cache) {
    expand(root, resolver, controller, cache, nullptr, false);
}

} // namespace brera
