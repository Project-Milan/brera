// The whole path over the example pack: its files to a document, a screen resolved and built,
// collections expanded, bindings applied, the tree laid out and turned into a draw list.
#include "brera/binding.hpp"
#include "brera/collection.hpp"
#include "brera/document.hpp"
#include "brera/draw.hpp"
#include "brera/factory.hpp"
#include "brera/layout.hpp"
#include "brera/localizer.hpp"
#include "brera/pack_source.hpp"
#include "brera/resolver.hpp"
#include "brera/screen_controller.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {

int failures = 0;

void expect(bool isTrue, const char* what) {
    std::printf("  %s %s\n", isTrue ? "ok  " : "FAIL", what);
    if (!isTrue) ++failures;
}

class DirectoryPack final : public brera::PackSource {
public:
    explicit DirectoryPack(std::string root) : mRoot(std::move(root)) {}

    std::string label() const override { return mRoot; }
    bool exists(const std::string& rel) const override { return std::filesystem::exists(mRoot + "/" + rel); }

    std::string readText(const std::string& rel) const override {
        std::ifstream file(mRoot + "/" + rel, std::ios::binary);
        if (!file) throw std::runtime_error("not found: " + rel);

        return {std::istreambuf_iterator<char>(file), {}};
    }

    std::vector<std::string> list(const std::string&, const std::string&) const override { return {}; }

private:
    std::string mRoot;
};

class OneText final : public brera::Localizer {
public:
    std::string get(const std::string& key) const override { return key == "market.title" ? "Night Market" : key; }
};

const brera::UIControl* find(const brera::UIControl& control, const std::string& name) {
    if (control.name == name) return &control;

    for (const brera::UIControl& child : control.children)
        if (const brera::UIControl* found = find(child, name)) return found;
    return nullptr;
}

int count(const brera::UIControl& control, const std::string& name) {
    int total = control.name == name ? 1 : 0;
    for (const brera::UIControl& child : control.children) total += count(child, name);
    return total;
}

brera::PropertyBag offer(const std::string& name, bool isSelected) {
    brera::PropertyBag bag;
    bag.set("#name", name);
    bag.set("#price", "10");
    bag.set("#icon", "textures/market/rope");
    bag.set("#is_selected", isSelected);
    bag.set("#is_sold_out", false);
    return bag;
}

} // namespace

int main() {
    const DirectoryPack pack(BRERA_EXAMPLE_PACK);
    brera::UiDocument document;
    const int added = document.addPack(pack);
    expect(added > 0 && document.parseErrors().empty(), "the pack's ui files load without errors");
    expect(document.find("market.market_screen") != nullptr, "the screen is in the document");
    expect(document.globals().contains("accent_color"), "the global variables are read");

    brera::UiResolver resolver(document);
    brera::UIControl root = brera::buildControl(resolver.resolve("market.market_screen"));
    expect(resolver.warnings().empty(), "the screen resolves without warnings");
    expect(find(root, "header") && find(root, "details"), "inherited controls are in the tree");

    const brera::UIControl* buy = find(root, "buy");
    expect(buy && buy->type == brera::ControlType::Button && buy->children.size() == 3,
           "a button inherits its three state faces");

    brera::BasicScreenController controller;
    controller.set("#coins", "1,240");
    controller.set("#selected_name", "Rope");
    controller.set("#stock_ratio", 0.5);
    controller.setCollection("offers", {offer("Rope", true), offer("Lantern", false)});

    const OneText texts;
    for (int pass = 0; pass < 2; ++pass) {
        brera::expandCollections(root, resolver, &controller);
        brera::applyBindings(root, controller.vars(), &controller);
        brera::solveLayout(root, 640, 360, nullptr, &texts);
    }
    expect(count(root, "selected_frame") == 2, "the grid makes one card per entry of its collection");

    const brera::UIControl* amount = find(root, "amount");
    expect(amount && amount->bag.has("#coins") && *amount->bag.get("#coins") == "1,240",
           "a global binding writes the controller's value into the control");

    const brera::UIControl* offers = find(root, "offers");
    const brera::UIControl* firstFrame = offers ? find(offers->children.front(), "selected_frame") : nullptr;
    const brera::UIControl* secondFrame = offers ? find(offers->children.back(), "selected_frame") : nullptr;
    expect(firstFrame && secondFrame && firstFrame->common.visible && !secondFrame->common.visible,
           "a collection binding reads each card's own entry");

    const brera::UIControl* header = find(root, "header");
    expect(header && header->rect.solved && header->rect.w == 640 && header->rect.y == 0,
           "the header spans the top of the viewport");
    expect(offers && offers->children.size() == 2 && offers->children[1].rect.x > offers->children[0].rect.x,
           "grid cells are laid out left to right");

    const brera::UIDrawList list = brera::buildDrawList(root, &texts);
    bool hasTitle = false;
    bool hasBoundTexture = false;
    for (const brera::UIDrawCmd& command : list.cmds) {
        hasTitle = hasTitle || command.text == "Night Market";
        hasBoundTexture = hasBoundTexture || command.texture == "textures/market/rope";
    }
    expect(!list.cmds.empty() && hasTitle, "label text is translated when drawn");
    expect(hasBoundTexture, "a bound texture reaches the draw list");

    std::printf("pack tests: %d failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
