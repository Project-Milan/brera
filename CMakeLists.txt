cmake_minimum_required(VERSION 3.20)
project(brera VERSION 0.1.0 LANGUAGES C CXX)

# Tests and examples build only when brera is the top-level project, not when it is pulled into
# another build.
option(BRERA_BUILD_TESTS "Build brera's tests" ${PROJECT_IS_TOP_LEVEL})
option(BRERA_BUILD_EXAMPLES "Build brera's example programs" ${PROJECT_IS_TOP_LEVEL})

# --- Dependencies. Each is fetched only when the including project has not already provided the
#     target, so a build that carries its own copy of one keeps using it. ---
include(FetchContent)
find_package(Threads REQUIRED)

if(NOT TARGET porta::porta)
    FetchContent_Declare(porta
        GIT_REPOSITORY https://github.com/Project-Milan/porta.git
        GIT_TAG 8db6c7c637abe8b753c3cfdcf183b9585caf9993)
    FetchContent_MakeAvailable(porta)
endif()

if(NOT TARGET duomo::duomo)
    FetchContent_Declare(duomo
        GIT_REPOSITORY https://github.com/Project-Milan/duomo.git
        GIT_TAG 908ed63fc6b3dec0af1848c4f357109adea429a4)
    FetchContent_MakeAvailable(duomo)
endif()

if(NOT TARGET nlohmann_json::nlohmann_json)
    FetchContent_Declare(nlohmann_json
        URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
        URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(nlohmann_json)
endif()

# --- Bundled third-party code (third_party/, with its own licence). ---

# QuickJS, the JavaScript engine animation sequence scripts run on. A project that already builds a
# `quickjs` target shares it.
if(NOT TARGET quickjs)
    add_library(quickjs STATIC
        third_party/quickjs/quickjs.c
        third_party/quickjs/cutils.c
        third_party/quickjs/libregexp.c
        third_party/quickjs/libunicode.c)
    target_include_directories(quickjs PUBLIC third_party/quickjs)
    target_compile_definitions(quickjs PRIVATE CONFIG_VERSION="2021-03-27" _GNU_SOURCE)
    target_link_libraries(quickjs PUBLIC Threads::Threads)
    if(NOT MSVC)
        target_compile_options(quickjs PRIVATE -w)
    endif()
endif()

# --- The library. ---
add_library(brera STATIC
    src/anim_manager.cpp
    src/anim_player.cpp
    src/anim_script.cpp
    src/animation.cpp
    src/binding.cpp
    src/collection.cpp
    src/document.cpp
    src/draw.cpp
    src/expression.cpp
    src/factory.cpp
    src/font.cpp
    src/interaction.cpp
    src/layout.cpp
    src/panorama.cpp
    src/raster.cpp
    src/resolver.cpp
    src/screen_prewarm.cpp
    src/sequence.cpp
    src/sequence_exec.cpp
    src/text_format.cpp
    src/timeline_anim.cpp
    src/types.cpp
    src/uianimation_asset.cpp)
add_library(brera::brera ALIAS brera)

target_include_directories(brera PUBLIC include)
target_compile_features(brera PUBLIC cxx_std_20)
target_link_libraries(brera
    PUBLIC porta::porta duomo::duomo nlohmann_json::nlohmann_json
    PRIVATE quickjs Threads::Threads)

if(MSVC)
    target_compile_options(brera PRIVATE /W4)
else()
    target_compile_options(brera PRIVATE -Wall -Wextra)
    # quickjs.h's inline helpers: their warnings stay out of ours.
    set_source_files_properties(src/anim_script.cpp PROPERTIES
        COMPILE_OPTIONS "-Wno-cast-function-type;-Wno-unused-parameter")
endif()

if(BRERA_BUILD_EXAMPLES)
    # brera-render: one screen of a pack to a PNG, through the library's CPU rasterizer.
    add_executable(brera-render examples/render.cpp)
    target_link_libraries(brera-render PRIVATE brera::brera)
    target_include_directories(brera-render SYSTEM PRIVATE third_party/stb)
    if(NOT MSVC)
        set_source_files_properties(examples/render.cpp PROPERTIES
            COMPILE_OPTIONS "-Wno-unused-function;-Wno-missing-field-initializers")
    endif()
endif()

if(BRERA_BUILD_TESTS)
    enable_testing()
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

    add_executable(interaction_tests tests/interaction_tests.cpp)
    target_link_libraries(interaction_tests PRIVATE brera::brera)
    add_test(NAME interaction_tests COMMAND interaction_tests)

    # The example pack, end to end.
    add_executable(pack_tests tests/pack_tests.cpp)
    target_link_libraries(pack_tests PRIVATE brera::brera)
    target_compile_definitions(pack_tests PRIVATE BRERA_EXAMPLE_PACK="${CMAKE_CURRENT_SOURCE_DIR}/examples/pack")
    add_test(NAME pack_tests COMMAND pack_tests)
endif()
