// UI animation script host (the QuickJS "bake" half).
//
// Minecraft Earth's UI "animation sequences" are JavaScript, run on an embedded QuickJS. Each file under
// a pack's `ui/animation/sequences/*.js` defines two globals:
//
//     getAnimationProperties()                       -> schema (typed templates:
//                                                        named structs of typed members)
//     getAnimationSequence(sequenceData, screenSize) -> a declarative animation tree of
//                                                        serial `{sequence:[…]}` / parallel
//                                                        `{parallel:[…]}` groups, leaf
//                                                        animation commands ({animation_name,
//                                                        state, layer, offset, speed, data,
//                                                        sound, …}) and named sync markers.
//
// HOW THE GAME USES IT:
// It evaluates each file into a SINGLE
// shared context and captures that file's two functions by reference right after its eval.
// When a control instantiates an animation, the game calls
// getAnimationSequence(data, {x,y}) **exactly once**, then parses the returned Json into a
// native chain/tree of animation nodes. Per frame,
// it samples those native nodes (an update(dt,
// control) per node); **the JS never runs per frame.** So: evaluate JS once to *bake* a
// sequence, then replay/sample it natively.
//
// This class is the bake half.
// One JSRuntime/JSContext; all scripts share the global object and
// the global lexical scope (so a helper file like event_helper.js — whose helpers are a mix
// of `function` globals and top-level `let` bindings — is visible to every later script,
// which QuickJS supports across separate evals). The native node tree + tick lives in
// ui_animation (built on top of this). JS values cross the boundary as nlohmann::json.
#pragma once

#include <memory>
#include <string>

#include <nlohmann/json.hpp>

namespace brera {

class AnimationScriptInterface {
public:
    AnimationScriptInterface();
    ~AnimationScriptInterface();
    AnimationScriptInterface(const AnimationScriptInterface&) = delete;
    AnimationScriptInterface& operator=(const AnimationScriptInterface&) = delete;

    // True once the QuickJS runtime + context are up.
    bool valid() const;

    // The `{x, y}` second argument passed to every script (scripts place things in screen
    // space from it). Mirrors setScreenSize; defaults to 0,0. Set before invoking.
    void setScreenSize(float w, float h);

    // Evaluate `source` into the shared context and capture its getAnimationSequence /
    // getAnimationProperties globals. `name` is the eval filename (stack traces; typically
    // the pack-relative path). Returns a script index (>= 0), or -1 on a compile/eval
    // exception (see lastError()). A file that defines neither global still gets an index —
    // it may exist only to populate shared helper globals (event_helper.js). Capturing the
    // functions right after each eval means a later file re-declaring the same global name
    // does not clobber an earlier script's captured function.
    int createScriptFromString(const std::string& name, const std::string& source);

    // Invoke script[idx]'s getAnimationSequence(data, {x,y}); returns the baked tree as JSON
    // (null on a missing function / exception — see lastError()). `data` is the sequence's
    // input (what the engine builds from the control's bindings).
    nlohmann::json getAnimationSequence(int scriptIdx, const nlohmann::json& data);

    // Invoke script[idx]'s getAnimationProperties(); returns the schema list as JSON (null
    // on a missing function / exception).
    nlohmann::json getAnimationProperties(int scriptIdx);

    // Number of scripts evaluated.
    int scriptCount() const;

    // Text of the last eval/call exception (with a JS stack when available). Empty if none.
    const std::string& lastError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> mImpl;
};

} // namespace brera
