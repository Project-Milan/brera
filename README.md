# brera

A JSON UI framework in C++20: it reads the screen definitions of a Minecraft-style resource pack
(`ui/*.json`), resolves their inheritance and variables, builds the controls, binds them to a
screen's data, lays them out, handles pointer and focus input, and turns the result into a list of
rectangles, images and text that any renderer can draw. It was written to run the interfaces of
Minecraft Earth and Minecraft: Bedrock Edition outside those games.

> Brera is part of [Project Milan](https://github.com/Project-Milan). It is unofficial and is not
> affiliated with, endorsed by, or connected to Microsoft or Mojang. It contains none of their code
> and none of the games' files: no screens, textures, fonts or texts.

![The example pack's market screen, rendered by brera](docs/example.png)

The picture above is `examples/pack`, a pack written for this repository, rendered by the
`brera-render` example with the data in `examples/market_data.json`. The cards come from a grid
bound to a collection, the texts and the stock bar from bindings, and the button is on its default
face. Below, the same screen with the pointer over the button, which has switched to its hover face.

![The same screen with the pointer over the button](docs/example-hover.png)

And two screens it was built for, drawn by brera inside clients that supply the games' own packs:
the journal of Minecraft Earth, and the creative inventory of Minecraft's Bedrock Edition over a
world. The pictures are screenshots; none of the files behind them are in this repository.

<img src="docs/earth-journal.png" width="320" alt="Minecraft Earth's journal screen, drawn by brera">

![Bedrock Edition's creative inventory, drawn by brera](docs/bedrock-inventory.png)

## What is in it

| Header | What it gives |
|---|---|
| `brera/document.hpp` | A pack's `ui/_ui_defs.json`, the files it lists and the global variables, merged across packs |
| `brera/resolver.hpp` | A definition with its `@parent` chain, `$variables` and conditional variables resolved |
| `brera/factory.hpp`, `brera/control.hpp` | The control tree built from a resolved definition |
| `brera/collection.hpp` | Grids and factories expanded over a controller's collections |
| `brera/binding.hpp`, `brera/expression.hpp` | Bindings (global, view, collection) and the expressions they may hold |
| `brera/screen_controller.hpp` | What a screen's data and behaviour plug into; a ready-made controller backed by a value bag |
| `brera/layout.hpp` | Sizes, anchors, offsets, stack panels and grids solved for a viewport |
| `brera/interaction.hpp` | Hover, press and activate from a pointer; focus navigation; scrolling, toggles, sliders, edit boxes |
| `brera/draw.hpp` | The draw list, and its tessellation into a triangle mesh with batches |
| `brera/font.hpp`, `brera/text_format.hpp` | Bitmap fonts, pre-rendered TrueType sheets, Unicode pages, word wrap, `§` formatting codes |
| `brera/animation.hpp` | The format's keyframe animations (`anim_type`: offset, size, alpha, colour, flip book and the rest) |
| `brera/uianimation_asset.hpp`, `brera/anim_player.hpp`, `brera/anim_manager.hpp`, `brera/sequence.hpp`, `brera/anim_script.hpp` | Minecraft Earth's `.uianimation` timelines: the binary asset, its player, state managers and the scripted sequences that schedule them |
| `brera/raster.hpp` | A CPU rasterizer for the mesh, for tests and screenshots |
| `brera/pack_source.hpp`, `brera/localizer.hpp` | The two interfaces a host implements: where files come from, and how text is translated |

The `.uianimation` format is documented separately in
[uianimation-format](https://github.com/Project-Milan/uianimation-format).

## What is not in it

- **A renderer.** Drawing stops at a mesh of textured, coloured triangles in batches. A GPU host
  uploads it; `brera/raster.hpp` draws it on the CPU.
- **Texture and font loading.** A host decodes images and hands the library their sizes and, for
  fonts, their pixels. The example uses stb_image.
- **Screen logic.** What a screen shows and what its buttons do belong to the host's controllers.
  The library asks a controller for values and collections and reports the buttons that fired.
- **Custom renderers.** A `custom` control (a 3D model, an item icon) is handed to the host to
  draw, through a callback.
- **The games.** No pack is included beyond the example, and nothing here knows what any
  particular screen of either game is supposed to contain.

## Showing a screen

```cpp
#include "brera/binding.hpp"
#include "brera/collection.hpp"
#include "brera/document.hpp"
#include "brera/draw.hpp"
#include "brera/factory.hpp"
#include "brera/layout.hpp"
#include "brera/resolver.hpp"
#include "brera/screen_controller.hpp"

brera::UiDocument document;
document.addPack(pack); // a brera::PackSource: the host's reader for a pack's files

brera::UiResolver resolver(document);
brera::UIControl root = brera::buildControl(resolver.resolve("market.market_screen"));

brera::BasicScreenController controller;
controller.set("#coins", "1,240");

while (running) {
    brera::expandCollections(root, resolver, &controller);
    brera::applyBindings(root, controller.vars(), &controller);
    brera::solveLayout(root, width, height, &font, &texts);

    const brera::UIDrawList list = brera::buildDrawList(root, &texts);
    const brera::UIMesh mesh = brera::tessellate(list, textureSize, &font);
    // Draw mesh.batches: each is a run of triangles with one texture and an optional clip.
}
```

`examples/render.cpp` is the complete version: a pack read from a directory, a `.lang` file, a
bitmap font, nine-slice sidecars, pointer input and the CPU rasterizer, in about 250 lines.

## A name nothing answers

A binding names a value (`#coins`) that the screen's controller is expected to provide. When
nothing provides it, the host decides: `applyBindings` takes an optional rule that is asked, per
name and target property, whether the control keeps what its JSON gives or reads as unset (a bound
`#visible` then hides). Without a rule everything is kept.

## Building

Brera needs a C++20 compiler and CMake 3.20. [porta](https://github.com/Project-Milan/porta),
[duomo](https://github.com/Project-Milan/duomo) and nlohmann/json are fetched when it is configured.
QuickJS is in `third_party/`.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build
```

To use it from another CMake project, add this repository as a subdirectory (or through
`FetchContent`) and link `brera::brera`. A porta, duomo, nlohmann/json or `quickjs` target the
including project already provides is used as it is.

The build also makes `brera-render`, which renders a screen to a PNG:

```sh
build/brera-render examples/pack market.market_screen example.png --data examples/market_data.json
build/brera-render examples/pack market.market_screen hover.png --data examples/market_data.json --pointer 400,228
```

## Licence

Public domain, under the [Unlicense](LICENSE). No copyright is claimed. The code in `third_party/`
and the example pack's font keep their own licences; see `third_party/README.md`.

This project makes heavy use of Claude and Claude Code, Anthropic's AI model and coding tool.
