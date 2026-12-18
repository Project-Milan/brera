#include "brera/anim_script.hpp"

// quickjs.h is vendored C; its `static inline` helpers trip -Wcast-function-type under our
// -Wall -Wextra. Suppressed for just this TU via a per-file CMake flag (see CMakeLists.txt).
extern "C" {
#include "quickjs.h"
}

#include <cstdint>
#include <vector>

namespace brera {

using nlohmann::json;

// Private state: owns the QuickJS runtime/context and the per-script captured function
// pairs, and holds the json <-> JSValue bridge.
// Kept out of the header so QuickJS stays an implementation
// detail — nothing that includes anim_script.hpp pulls in quickjs.h.
struct AnimationScriptInterface::Impl {
    JSRuntime* rt = nullptr;
    JSContext* ctx = nullptr;
    float screenW = 0.0f;
    float screenH = 0.0f;
    std::string lastError;

    struct Script {
        JSValue getSequence;   // owned ref (may be undefined)
        JSValue getProperties; // owned ref (may be undefined)
    };
    std::vector<Script> scripts;

    Impl() {
        rt = JS_NewRuntime();
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
        // ASan's redzones make the interpreter's C frames several times larger: the default 256 KB
        // JS stack budget overflows a few calls into the sequence scripts' recursion.
        if (rt) JS_SetMaxStackSize(rt, 4 * 256 * 1024);
#endif
#endif
        if (rt) ctx = JS_NewContext(rt);
    }

    ~Impl() {
        if (ctx) {
            for (auto& s : scripts) {
                JS_FreeValue(ctx, s.getSequence);
                JS_FreeValue(ctx, s.getProperties);
            }
            JS_FreeContext(ctx);
        }
        if (rt) JS_FreeRuntime(rt);
    }

    // Capture the current pending exception into lastError (message + JS stack if any).
    void recordException() {
        if (!ctx) return;
        JSValue e = JS_GetException(ctx);
        const char* s = JS_ToCString(ctx, e);
        lastError = s ? s : "<exception>";
        if (s) JS_FreeCString(ctx, s);
        if (JS_IsError(ctx, e)) {
            JSValue st = JS_GetPropertyStr(ctx, e, "stack");
            if (!JS_IsUndefined(st)) {
                const char* ss = JS_ToCString(ctx, st);
                if (ss) {
                    lastError += '\n';
                    lastError += ss;
                    JS_FreeCString(ctx, ss);
                }
            }
            JS_FreeValue(ctx, st);
        }
        JS_FreeValue(ctx, e);
    }

    // nlohmann::json -> JSValue (a fresh, owned value; the SetProperty* calls below steal
    // the element/member refs, so nested values are not leaked).
    JSValue toJs(const json& j) {
        switch (j.type()) {
        case json::value_t::null: return JS_NULL;
        case json::value_t::boolean: return JS_NewBool(ctx, j.get<bool>());
        case json::value_t::number_integer: return JS_NewInt64(ctx, j.get<int64_t>());
        case json::value_t::number_unsigned: return JS_NewInt64(ctx, static_cast<int64_t>(j.get<uint64_t>()));
        case json::value_t::number_float: return JS_NewFloat64(ctx, j.get<double>());
        case json::value_t::string: {
            const std::string& s = j.get_ref<const std::string&>();
            return JS_NewStringLen(ctx, s.data(), s.size());
        }
        case json::value_t::array: {
            JSValue arr = JS_NewArray(ctx);
            uint32_t i = 0;
            for (const auto& e : j) JS_SetPropertyUint32(ctx, arr, i++, toJs(e));
            return arr;
        }
        case json::value_t::object: {
            JSValue obj = JS_NewObject(ctx);
            for (auto it = j.begin(); it != j.end(); ++it)
                JS_SetPropertyStr(ctx, obj, it.key().c_str(), toJs(it.value()));
            return obj;
        }
        default: return JS_NULL;
        }
    }

    // JSValue -> nlohmann::json. Integers keep QuickJS's int tag (so layer/color come back
    // as integers, offsets/speeds as doubles), arrays preserve order, objects take their
    // own enumerable string keys. Does not take ownership of `v`.
    json fromJs(JSValueConst v) {
        if (JS_IsUndefined(v) || JS_IsNull(v)) return nullptr;
        if (JS_IsBool(v)) return JS_ToBool(ctx, v) != 0;
        if (JS_IsNumber(v)) {
            if (JS_VALUE_GET_TAG(v) == JS_TAG_INT) {
                int32_t i = 0;
                JS_ToInt32(ctx, &i, v);
                return static_cast<int64_t>(i);
            }
            double d = 0.0;
            JS_ToFloat64(ctx, &d, v);
            return d;
        }
        if (JS_IsString(v)) {
            const char* s = JS_ToCString(ctx, v);
            json r = s ? json(std::string(s)) : json(std::string());
            if (s) JS_FreeCString(ctx, s);
            return r;
        }
        // Arrays before objects: an array is also an object.
        if (JS_IsArray(ctx, v)) {
            json arr = json::array();
            uint32_t len = 0;
            JSValue lv = JS_GetPropertyStr(ctx, v, "length");
            JS_ToUint32(ctx, &len, lv);
            JS_FreeValue(ctx, lv);
            for (uint32_t i = 0; i < len; ++i) {
                JSValue e = JS_GetPropertyUint32(ctx, v, i);
                arr.push_back(fromJs(e));
                JS_FreeValue(ctx, e);
            }
            return arr;
        }
        if (JS_IsObject(v)) {
            json obj = json::object();
            JSPropertyEnum* tab = nullptr;
            uint32_t n = 0;
            if (JS_GetOwnPropertyNames(ctx, &tab, &n, v, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) == 0) {
                for (uint32_t i = 0; i < n; ++i) {
                    const char* key = JS_AtomToCString(ctx, tab[i].atom);
                    JSValue pv = JS_GetProperty(ctx, v, tab[i].atom);
                    obj[key ? key : ""] = fromJs(pv);
                    JS_FreeValue(ctx, pv);
                    if (key) JS_FreeCString(ctx, key);
                    JS_FreeAtom(ctx, tab[i].atom);
                }
                js_free(ctx, tab);
            }
            return obj;
        }
        return nullptr;
    }

    // Call `fn` as getAnimationSequence/getAnimationProperties: argv = (data, {x,y}).
    json invoke(JSValueConst fn, const json& data) {
        if (!ctx || !JS_IsFunction(ctx, fn)) return nullptr;
        JSValue argData = toJs(data);
        JSValue screen = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, screen, "x", JS_NewFloat64(ctx, screenW));
        JS_SetPropertyStr(ctx, screen, "y", JS_NewFloat64(ctx, screenH));
        JSValue argv[2] = {argData, screen};
        JSValue ret = JS_Call(ctx, fn, JS_UNDEFINED, 2, argv);
        JS_FreeValue(ctx, argData);
        JS_FreeValue(ctx, screen);
        json out;
        if (JS_IsException(ret)) {
            recordException();
            out = nullptr;
        } else {
            out = fromJs(ret);
        }
        JS_FreeValue(ctx, ret);
        return out;
    }
};

AnimationScriptInterface::AnimationScriptInterface() : mImpl(std::make_unique<Impl>()) {}
AnimationScriptInterface::~AnimationScriptInterface() = default;

bool AnimationScriptInterface::valid() const { return mImpl->rt && mImpl->ctx; }

void AnimationScriptInterface::setScreenSize(float w, float h) {
    mImpl->screenW = w;
    mImpl->screenH = h;
}

int AnimationScriptInterface::scriptCount() const { return static_cast<int>(mImpl->scripts.size()); }

const std::string& AnimationScriptInterface::lastError() const { return mImpl->lastError; }

int AnimationScriptInterface::createScriptFromString(const std::string& name, const std::string& source) {
    if (!mImpl->ctx) return -1;
    JSValue r = JS_Eval(mImpl->ctx, source.c_str(), source.size(), name.c_str(), JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(r)) {
        mImpl->recordException();
        JS_FreeValue(mImpl->ctx, r);
        return -1;
    }
    JS_FreeValue(mImpl->ctx, r);

    JSValue g = JS_GetGlobalObject(mImpl->ctx);
    Impl::Script s;
    s.getSequence = JS_GetPropertyStr(mImpl->ctx, g, "getAnimationSequence");
    s.getProperties = JS_GetPropertyStr(mImpl->ctx, g, "getAnimationProperties");
    JS_FreeValue(mImpl->ctx, g);
    mImpl->scripts.push_back(s);
    return static_cast<int>(mImpl->scripts.size()) - 1;
}

nlohmann::json AnimationScriptInterface::getAnimationSequence(int idx, const nlohmann::json& data) {
    if (idx < 0 || idx >= static_cast<int>(mImpl->scripts.size())) return nullptr;
    return mImpl->invoke(mImpl->scripts[idx].getSequence, data);
}

nlohmann::json AnimationScriptInterface::getAnimationProperties(int idx) {
    if (idx < 0 || idx >= static_cast<int>(mImpl->scripts.size())) return nullptr;
    return mImpl->invoke(mImpl->scripts[idx].getProperties, json(nullptr));
}

} // namespace brera
