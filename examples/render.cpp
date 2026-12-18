// brera-render: one screen of a pack, with data from a JSON file, to a PNG.
//
//   brera-render <pack-dir> <namespace.screen> <out.png> [--data file.json] [--size WxH]
//                [--scale N] [--pointer x,y] [--font-pack dir]
//
// It is also the shortest complete host: a pack read from a directory, a string table, a bitmap
// font, a controller that answers bindings from a value bag, and the steps from a screen's JSON to
// pixels. A real host does the same every frame and hands the mesh to its GPU instead.
#include "brera/binding.hpp"
#include "brera/collection.hpp"
#include "brera/document.hpp"
#include "brera/draw.hpp"
#include "brera/factory.hpp"
#include "brera/font.hpp"
#include "brera/interaction.hpp"
#include "brera/layout.hpp"
#include "brera/localizer.hpp"
#include "brera/pack_source.hpp"
#include "brera/raster.hpp"
#include "brera/resolver.hpp"
#include "brera/screen_controller.hpp"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include "stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>

namespace {

// A pack that is a directory on disk.
class DirectoryPack final : public brera::PackSource {
public:
    explicit DirectoryPack(std::string root) : mRoot(std::move(root)) {}

    std::string label() const override { return mRoot; }
    bool exists(const std::string& rel) const override { return std::filesystem::exists(path(rel)); }

    std::string readText(const std::string& rel) const override {
        std::ifstream file(path(rel), std::ios::binary);
        if (!file) throw std::runtime_error("not found: " + path(rel).string());

        return {std::istreambuf_iterator<char>(file), {}};
    }

    std::vector<std::string> list(const std::string& subdir, const std::string& ext) const override {
        std::vector<std::string> found;
        if (!std::filesystem::is_directory(path(subdir))) return found;

        for (const auto& entry : std::filesystem::recursive_directory_iterator(path(subdir))) {
            const std::string rel = std::filesystem::relative(entry.path(), mRoot).generic_string();
            if (entry.is_regular_file() && rel.ends_with(ext)) found.push_back(rel);
        }
        return found;
    }

    // A texture by its pack path without extension; invalid when the pack has no such PNG.
    brera::Image loadTexture(const std::string& name) const {
        brera::Image image;
        int width = 0;
        int height = 0;
        int channels = 0;
        stbi_uc* pixels = stbi_load(path(name + ".png").string().c_str(), &width, &height, &channels, 4);
        if (!pixels) return image;

        image.width = width;
        image.height = height;
        image.rgba.assign(pixels, pixels + static_cast<size_t>(width) * height * 4);
        stbi_image_free(pixels);
        return image;
    }

private:
    std::filesystem::path path(const std::string& rel) const { return std::filesystem::path(mRoot) / rel; }

    std::string mRoot;
};

// The pack's texts/en_US.lang: `key=value` lines, "##" starts a comment.
class LangFile final : public brera::Localizer {
public:
    explicit LangFile(const DirectoryPack& pack) {
        if (!pack.exists("texts/en_US.lang")) return;

        std::istringstream lines(pack.readText("texts/en_US.lang"));
        for (std::string line; std::getline(lines, line);) {
            const size_t comment = line.find("##");
            if (comment != std::string::npos) line.erase(comment);
            const size_t equals = line.find('=');
            if (equals != std::string::npos) mTexts[line.substr(0, equals)] = line.substr(equals + 1);
        }
    }

    std::string get(const std::string& key) const override {
        const auto it = mTexts.find(key);
        return it == mTexts.end() ? key : it->second;
    }

private:
    std::unordered_map<std::string, std::string> mTexts;
};

struct Options {
    std::string packDir;
    std::string screen;
    std::string output;
    std::string dataFile;
    std::string fontPackDir; // the pack whose font/default8.png is used; the screen's own when empty
    float width = 640;
    float height = 360;
    float scale = 2;
    bool hasPointer = false;
    brera::Vec2 pointer{0, 0};
};

bool parseOptions(int argc, char** argv, Options& options) {
    if (argc < 4) return false;

    options.packDir = argv[1];
    options.screen = argv[2];
    options.output = argv[3];
    for (int i = 4; i + 1 < argc; i += 2) {
        const std::string flag = argv[i];
        const char* value = argv[i + 1];
        if (flag == "--data") options.dataFile = value;
        else if (flag == "--font-pack") options.fontPackDir = value;
        else if (flag == "--scale") options.scale = std::strtof(value, nullptr);
        else if (flag == "--size") std::sscanf(value, "%fx%f", &options.width, &options.height);
        else if (flag == "--pointer")
            options.hasPointer = std::sscanf(value, "%f,%f", &options.pointer.x, &options.pointer.y) == 2;
        else return false;
    }
    return true;
}

// The controller: every "#name" under "globals" answers a binding, every array under "collections"
// feeds the grid or factory that names it.
void fillController(brera::BasicScreenController& controller, const std::string& dataFile) {
    if (dataFile.empty()) return;

    std::ifstream file(dataFile);
    const nlohmann::json data = nlohmann::json::parse(file, nullptr, true, true);
    const nlohmann::json globals = data.value("globals", nlohmann::json::object());
    for (const auto& [name, value] : globals.items()) controller.set(name, value);

    const nlohmann::json collections = data.value("collections", nlohmann::json::object());
    for (const auto& [name, entries] : collections.items()) {
        brera::Collection collection;
        for (const nlohmann::json& entry : entries) {
            brera::PropertyBag bag;
            for (const auto& [key, value] : entry.items()) bag.set(key, value);
            collection.push_back(std::move(bag));
        }
        controller.setCollection(name, std::move(collection));
    }
}

} // namespace

int main(int argc, char** argv) {
    Options options;
    if (!parseOptions(argc, argv, options)) {
        std::fprintf(stderr, "usage: brera-render <pack-dir> <namespace.screen> <out.png> [--data file.json] "
                             "[--size WxH] [--scale N] [--pointer x,y] [--font-pack dir]\n");
        return 2;
    }

    // The pack: its screen definitions, its texts, its textures (loaded once, by name).
    const DirectoryPack pack(options.packDir);
    brera::UiDocument document;
    document.addPack(pack);
    const LangFile texts(pack);
    std::unordered_map<std::string, brera::Image> textures;
    const auto texture = [&](const std::string& name) -> const brera::Image* {
        auto it = textures.find(name);
        if (it == textures.end()) it = textures.emplace(name, pack.loadTexture(name)).first;
        return it->second.valid() ? &it->second : nullptr;
    };
    const brera::TexSizeFn textureSize = [&](const std::string& name, float& width, float& height) {
        const brera::Image* image = texture(name);
        if (!image) return false;

        width = static_cast<float>(image->width);
        height = static_cast<float>(image->height);
        return true;
    };
    const brera::NineSliceMetaFn nineSlice = [&](const std::string& name, std::vector<float>& size) {
        if (!pack.exists(name + ".json")) return false;

        const nlohmann::json slice = pack.readJson(name + ".json").value("nineslice_size", nlohmann::json());
        if (slice.is_number()) size = {slice.get<float>()};
        else if (slice.is_array()) size = slice.get<std::vector<float>>();
        return !size.empty();
    };

    // The font: a 16x16 sheet of ASCII glyphs, from this pack or the one named for it.
    if (!options.fontPackDir.empty())
        textures.emplace("font/default8", DirectoryPack(options.fontPackDir).loadTexture("font/default8"));
    const brera::Image* sheet = texture("font/default8");
    if (!sheet) {
        std::fprintf(stderr, "no font/default8.png in the pack (or the --font-pack)\n");
        return 1;
    }
    const brera::BitmapFont font(*sheet, "font/default8");

    // The screen: resolved from its JSON, built into controls.
    brera::UiResolver resolver(document);
    brera::UIControl root = brera::buildControl(resolver.resolve(options.screen));
    if (root.children.empty()) {
        std::fprintf(stderr, "%s: no such screen, or it is empty\n", options.screen.c_str());
        return 1;
    }
    brera::BasicScreenController controller;
    fillController(controller, options.dataFile);

    // A frame, twice: the second pass binds and lays out the items the first one created.
    brera::UiInteraction interaction;
    for (int pass = 0; pass < 2; ++pass) {
        brera::expandCollections(root, resolver, &controller);
        brera::applyBindings(root, controller.vars(), &controller);
        brera::applyTextureNineSlice(root, nineSlice);
        brera::solveLayout(root, options.width, options.height, &font, &texts);

        brera::UiInputFrame input;
        input.pointer.present = options.hasPointer;
        input.pointer.pos = options.pointer;
        interaction.setInput(input);
        interaction.update(root);
    }

    // Draw: a list of primitives, tessellated to triangles, rasterized on the CPU.
    const brera::UIDrawList list = brera::buildDrawList(root, &texts);
    const brera::UIMesh mesh = brera::tessellate(list, textureSize, &font);
    brera::Image image = brera::blankImage(static_cast<int>(options.width * options.scale),
                                           static_cast<int>(options.height * options.scale), {0, 0, 0, 1});
    brera::rasterize(mesh, texture, image, options.scale);

    std::printf("%s: %zu controls drawn, %zu commands, %zu triangles\n", options.screen.c_str(), list.controlsDrawn,
                list.cmds.size(), mesh.vertices.size() / 3);
    const bool wasWritten =
        stbi_write_png(options.output.c_str(), image.width, image.height, 4, image.rgba.data(), image.width * 4) != 0;
    return wasWritten ? 0 : 1;
}
