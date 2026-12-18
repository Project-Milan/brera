#include "brera/anim_player.hpp"
#include "brera/expression.hpp"

#include "brera/anim_manager.hpp"
#include "brera/log.hpp"
#include "brera/pack_source.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <stdexcept>

namespace brera {

namespace {

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// The sample context: the command's data and the screen/canvas sizes for screen → canvas keys.
struct SampleCtx {
    const UiAnimationAsset* asset = nullptr;
    const nlohmann::json* data = nullptr;
    float screenW = 1, screenH = 1, canvasW = 1;
};

// one key's value (x, y) for component `comp` (0 = x, 1 = y).
Vec2 keyValue(const UiAnimGroup& g, size_t ki, int comp, const SampleCtx& sc) {
    const UiAnimKey& k = g.keys[ki];
    Vec2 v{k.value[0], k.value[1]};
    if (k.flag & 1) {
        // From the command's data: blob[section 4 names[handle]].
        v = {0, 0};
        const std::string* name =
            (sc.asset && k.handle < sc.asset->variables.size()) ? &sc.asset->variables[k.handle] : nullptr;
        if (name && sc.data && sc.data->is_object()) {
            auto it = sc.data->find(*name);
            if (it != sc.data->end()) {
                const nlohmann::json& d = *it;
                auto num = [](const nlohmann::json& j) { return j.is_number() ? j.get<float>() : 0.0f; };
                if (g.kind == 1 && d.is_array() && d.size() >= 2) v = {num(d[0]), num(d[1])};
                else if (g.kind == 2) v.x = num(d);
                else if (d.is_array())
                    v.x = static_cast<size_t>(comp) < d.size() ? num(d[static_cast<size_t>(comp)]) : 0.0f;
                else v.x = num(d);
            }
        }
    } else if (g.kind == 2) {
        v = {static_cast<float>(k.handle), 0};
    }
    if (k.flag & 2) {
        // Screen pixels → canvas units about the centre.
        const float f = sc.canvasW / sc.screenW;
        if (g.kind == 1) {
            v.x = (v.x - sc.screenW * 0.5f) * f;
            v.y = (v.y - sc.screenH * 0.5f) * f;
        } else if (g.kind == 0) {
            v.x = (v.x - (comp == 0 ? sc.screenW : sc.screenH) * 0.5f) * f;
        }
    }
    if ((k.flag & 4) && ki > 0) {
        const Vec2 prev = keyValue(g, ki - 1, comp, sc); // relative to the previous key
        v.x += prev.x;
        if (g.kind == 1) v.y += prev.y;
    }
    return v;
}

float bezierEase(float u, const float b[4]) {
    // Solve x(t) = u (Newton, as the engine), return y(t). Control points (b0,b1), (b2,b3).
    float t = u;
    for (int i = 0; i < 4; ++i) {
        const float s = std::clamp(t, 0.0f, 1.0f), r = 1.0f - s;
        const float x = 3 * r * r * s * b[0] + 3 * r * s * s * b[2] + s * s * s;
        const float dx = 3 * r * r * b[0] + 6 * r * s * (b[2] - b[0]) + 3 * s * s * (1 - b[2]);
        if (dx == 0.0f) break;
        t -= (x - u) / dx;
    }
    const float s = std::clamp(t, 0.0f, 1.0f), r = 1.0f - s;
    return 3 * r * r * s * b[1] + 3 * r * s * s * b[3] + s * s * s;
}

// sample a keyframe group at time t.
Vec2 sampleGroup(const UiAnimGroup& g, float t, int comp, const SampleCtx& sc) {
    if (g.keys.empty()) return {0, 0};
    if (g.keys.size() == 1 || t <= g.keys.front().time) return keyValue(g, 0, comp, sc);
    for (size_t i = 0; i + 1 < g.keys.size(); ++i) {
        const UiAnimKey& a = g.keys[i];
        const UiAnimKey& b = g.keys[i + 1];
        if (t < a.time || t >= b.time) continue;
        const float span = b.time - a.time;
        float u = span > 1e-6f ? (t - a.time) / span : 1.0f;
        if (a.interp == 1 && a.hasBezier) u = bezierEase(u, a.bezier);
        else if (a.interp != 0) u = 0.0f; // stepped
        const Vec2 va = keyValue(g, i, comp, sc);
        if (g.kind == 2) return va;
        const Vec2 vb = keyValue(g, i + 1, comp, sc);
        return {va.x + (vb.x - va.x) * u, va.y + (vb.y - va.y) * u};
    }
    return keyValue(g, g.keys.size() - 1, comp, sc);
}

struct ChannelSample {
    Vec2 translation{0, 0};
    Vec2 scale{1, 1};
    float alpha = 1;
    int resource = -1;
    bool custom = false;
};

ChannelSample sampleChannel(const UiAnimChannel& c, float t, const SampleCtx& sc) {
    ChannelSample s;
    auto group = [&](uint32_t gi) -> const UiAnimGroup* { return gi < c.groups.size() ? &c.groups[gi] : nullptr; };
    if (c.components[0].present) {
        const UiAnimGroup* ga = group(c.components[0].groupA);
        const UiAnimGroup* gb = group(c.components[0].groupB);
        if (ga && ga->kind == 1) s.translation = sampleGroup(*ga, t, 0, sc);
        else {
            if (ga) s.translation.x = sampleGroup(*ga, t, 0, sc).x;
            if (gb) s.translation.y = sampleGroup(*gb, t, 1, sc).x;
        }
    }
    if (c.components[1].present)
        if (const UiAnimGroup* g = group(c.components[1].groupA)) s.scale = sampleGroup(*g, t, 0, sc);
    if (c.components[2].present)
        if (const UiAnimGroup* g = group(c.components[2].groupA)) s.alpha = sampleGroup(*g, t, 0, sc).x;
    if (c.components[4].present)
        if (const UiAnimGroup* g = group(c.components[4].groupA))
            s.resource = static_cast<int>(sampleGroup(*g, t, 0, sc).x);
    s.custom = c.components[6].present;
    return s;
}

// Every layer of the asset at time t, each already carried through its chain of parents. A parent
// always sits earlier in the asset, so one forward pass sees it composed before its children.
std::vector<ChannelSample> sampleLayers(const UiAnimationAsset& asset, float t, const SampleCtx& sc) {
    std::vector<ChannelSample> samples;
    samples.reserve(asset.channels.size());

    for (const UiAnimChannel& channel : asset.channels) {
        ChannelSample sample = sampleChannel(channel, t, sc);
        if (channel.parentIndex < samples.size()) {
            const ChannelSample& parent = samples[channel.parentIndex];
            const UiAnimLayerTransform world =
                composeLayerTransform({parent.translation, parent.scale}, {sample.translation, sample.scale});
            sample.translation = world.translation;
            sample.scale = world.scale;
        }
        samples.push_back(sample);
    }

    return samples;
}

// A data colour: the scripts pass ARGB integers (0xFF000000 + rgb).
Vec4 argbColor(uint32_t argb) {
    return {((argb >> 16) & 0xff) / 255.0f, ((argb >> 8) & 0xff) / 255.0f, (argb & 0xff) / 255.0f,
            ((argb >> 24) & 0xff) / 255.0f};
}

// A layer's colour: the command's data member, else the asset's default for it (its header).
bool dataColor(const nlohmann::json* data, const UiAnimationAsset& asset, const std::string& name, Vec4& out) {
    if (name.empty()) return false;
    if (data && data->is_object()) {
        auto it = data->find(name);
        if (it != data->end() && it->is_number()) {
            out = argbColor(static_cast<uint32_t>(static_cast<int64_t>(it->get<double>())));
            return true;
        }
    }
    uint32_t argb = 0;
    if (!asset.blobDefaultU32(name, argb)) return false;
    out = argbColor(argb);
    return true;
}

std::string dataText(const nlohmann::json* data, const std::string& name) {
    if (!data || name.empty() || !data->is_object()) return {};
    auto it = data->find(name);
    if (it == data->end()) return {};
    if (it->is_string()) return it->get<std::string>();
    if (it->is_number_integer()) return std::to_string(it->get<long long>());
    if (it->is_number()) return numberText(it->get<double>());
    return {};
}

} // namespace

// --- library -----------------------------------------------------------------------------------
UiAnimAssetLibrary UiAnimAssetLibrary::load(const std::vector<const PackSource*>& stack) {
    UiAnimAssetLibrary lib;
    for (const PackSource* p : stack) {
        if (!p) continue;
        const std::string dir = "ui/animation/assets";
        for (const std::string& rel : p->list(dir, ".uianimation")) {
            std::string key = rel;
            if (key.starts_with(dir + "/")) key = key.substr(dir.size() + 1);
            key = lower(key.substr(0, key.size() - std::string(".uianimation").size()));
            if (lib.mAssets.contains(key)) continue; // higher-priority pack wins
            std::string bytes;
            try {
                bytes = p->readText(rel);
            } catch (const std::runtime_error&) { /* unreadable: parsed as empty, the asset is invalid and skipped */
            }
            auto a = std::make_shared<UiAnimationAsset>(
                parseUiAnimation(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()));
            if (a->valid) lib.mAssets.emplace(key, std::move(a));
        }
    }
    return lib;
}

const UiAnimationAsset* UiAnimAssetLibrary::find(const std::string& animationName) const {
    auto it = mAssets.find(lower(animationName));
    return it == mAssets.end() ? nullptr : it->second.get();
}

float UiAnimAssetLibrary::stateDuration(const std::string& animationName, const std::string& state,
                                        const std::string& endState) const {
    const UiAnimationAsset* a = find(animationName);
    if (!a) return 0.0f;
    UiAnimState s;
    return resolveAnimState(*a, state, s, endState) ? s.duration : 0.0f;
}

float UiAnimAssetLibrary::commandDuration(const SeqEntry& e) const {
    const float span = e.length > 0.0f ? e.length : stateDuration(e.animationName, e.state, e.endState);
    return span / (e.speed > 0.0f ? e.speed : 1.0f);
}

bool resolveAnimState(const UiAnimationAsset& asset, const std::string& state, UiAnimState& out,
                      const std::string& endState) {
    if (state.empty()) {
        out = {std::string{}, 0.0f, asset.duration};
        return true;
    }
    const UiAnimState* s = asset.stateByName(state);
    if (!s) return false;
    out = *s;
    if (!endState.empty())
        if (const UiAnimState* e = asset.stateByName(endState); e && e->start >= s->start)
            out.duration = e->start - s->start + e->duration;
    return true;
}

// --- player ------------------------------------------------------------------------------------
UiAnimSequencePlayer::UiAnimSequencePlayer(const UiAnimAssetLibrary& lib, std::vector<SeqEntry> timeline)
    : mLib(lib), mPlayer(std::move(timeline)) {}

void UiAnimSequencePlayer::update(float dt, const EventFn& onEvent) {
    const std::vector<const SeqEntry*> fired = mPlayer.tick(dt);
    // A command with `end_at` holds its final pose until that marker (the chest's Enter → Item_Fly_0, an
    // item's Fly → Item_End_i); one without lives until its serial step ends (so a reward's name stays
    // until the item moves on to its row) or its state has played, whichever is later. Looping states
    // run until their marker.
    for (auto it = mLive.begin(); it != mLive.end();) {
        const Instance& in = it->second;
        const bool finished = !in.loop && in.endAt.empty() &&
                              (mPlayer.clock() - in.started) * in.speed >= in.state.duration &&
                              mPlayer.clock() >= in.holdUntil;
        it = finished ? mLive.erase(it) : std::next(it);
    }
    for (const SeqEntry* e : fired) {
        switch (e->kind) {
        case SeqEntryKind::Command: {
            const UiAnimationAsset* asset = mLib.find(e->animationName);
            UiAnimState state;
            const bool hasState = asset && resolveAnimState(*asset, e->state, state, e->endState);
            PORTA_DEBUG(kAnimLog, "{:.2f} {} {} layer={} asset={} state={} endAt={}", e->time, e->animationName,
                        e->state, e->layer, asset != nullptr, hasState, e->endAt);
            if (!hasState) break; // an animation we don't have: skipped, as the engine logs
            const int serial = mSerial++;
            Instance& in = mLive[serial];
            in.serial = serial;
            in.asset = asset;
            in.state = state;
            in.started = e->time;
            in.speed = e->speed > 0.0f ? e->speed : 1.0f;
            // `time` with stretch_time: the span is stretched (or squeezed) to play over that time.
            if (e->length > 0.0f && e->stretchTime && state.duration > 0.0f)
                in.speed = state.duration * in.speed / e->length;
            in.scale = e->scale;
            in.animScale = e->animationScale;
            in.positionOffset = {0, 0};
            if (e->positionOffset.is_array() && e->positionOffset.size() >= 2 && e->positionOffset[0].is_number() &&
                e->positionOffset[1].is_number())
                in.positionOffset = {e->positionOffset[0].get<float>(), e->positionOffset[1].get<float>()};
            in.loop = e->loop;
            in.layer = e->layer;
            in.endAt = e->endAt;
            in.holdUntil = e->holdUntil;
            in.data = e->data;
            if (e->position.is_array() && e->position.size() >= 2) {
                in.hasPosition = true;
                in.position = {e->position[0].get<float>(), e->position[1].get<float>()};
            }
            in.control = e->control;
            in.controlLayers.clear();
            if (e->controlLayers.is_object())
                for (const auto& [ch, ctl] : e->controlLayers.items())
                    if (ctl.is_string()) in.controlLayers[ch] = ctl.get<std::string>();
            break;
        }
        case SeqEntryKind::Marker:
            for (auto it = mLive.begin(); it != mLive.end();)
                it = (!it->second.endAt.empty() && it->second.endAt == e->markerName) ? mLive.erase(it) : std::next(it);
            break;
        default:
            if (onEvent) onEvent(*e);
            break;
        }
    }
}

UiAnimLayerTransform composeLayerTransform(const UiAnimLayerTransform& parent, const UiAnimLayerTransform& child) {
    UiAnimLayerTransform world;
    world.translation = {parent.translation.x + child.translation.x * parent.scale.x,
                         parent.translation.y + child.translation.y * parent.scale.y};
    world.scale = {child.scale.x * parent.scale.x, child.scale.y * parent.scale.y};
    return world;
}

float UiAnimSequencePlayer::instanceTime(const Instance& in) const {
    float local = (mPlayer.clock() - in.started) * in.speed;
    if (in.loop && in.state.duration > 0.0f) local = std::fmod(std::max(local, 0.0f), in.state.duration);
    return in.state.start + std::clamp(local, 0.0f, in.state.duration);
}

void UiAnimSequencePlayer::poseControls(UIControl& root) {
    for (const auto& [key, in] : mLive) {
        if (in.control.empty() && in.controlLayers.empty()) continue;
        // `control_layers` without a `control` map layers to controls anywhere on the screen
        // (level_up_sequence_closing's "button": "Fade Out Button").
        std::vector<UIControl*> targets =
            in.control.empty() ? std::vector<UIControl*>{&root} : resolveControlSelector(root, in.control);
        if (targets.empty()) continue;
        UIControl& target = *targets.front();
        if (target.rect.solved && !in.control.empty())
            mAnchors[in.control] = {target.rect.x + target.rect.w / 2, target.rect.y + target.rect.h / 2};
        const float t = instanceTime(in);
        for (const UiAnimChannel& ch : in.asset->channels) {
            auto layer = in.controlLayers.find(ch.name);
            if (layer == in.controlLayers.end()) continue;
            UIControl* c = layer->second == "this" ? &target : findControlByAnimationName(target, layer->second);
            if (c) poseControlFromChannel(*c, ch, t);
        }
    }
}

void UiAnimSequencePlayer::emit(float screenW, float screenH, std::vector<UiAnimElement>& out) const {
    for (const auto& [key, in] : mLive) {
        const UiAnimationAsset& a = *in.asset;
        const float t = instanceTime(in);

        SampleCtx sc;
        sc.asset = &a;
        sc.data = in.data.is_null() ? nullptr : &in.data;
        sc.screenW = screenW;
        sc.screenH = screenH;
        Vec2 anchor = in.hasPosition ? in.position : Vec2{screenW * 0.5f, screenH * 0.5f};
        if (!in.control.empty()) {
            auto at = mAnchors.find(in.control);
            if (at == mAnchors.end()) continue; // its control isn't laid out (yet)
            anchor = at->second;
        }
        anchor.x += in.positionOffset.x;
        anchor.y += in.positionOffset.y;

        // "Origin" is the hosting control's own relative transform
        // not a parent of the temporary
        // elements — several assets keep it at opacity 0 while their layers show. It isn't drawn.
        ChannelSample origin;
        // The asset's authoring canvas in pixels — the header words read as "subId" (0x465 = 1125)
        // and "magic" (0x984 = 2436), which the game hands the
        // sampler. Translations, data positions, layer sizes and font sizes are all in these pixels.
        const float canvasW = a.subId > 0 ? static_cast<float>(a.subId) : 1125.0f;
        sc.canvasW = canvasW;
        const float k = screenW / canvasW; // asset pixels → logical pixels
        int originIdx = a.channelByName("Origin");

        const std::vector<ChannelSample> samples = sampleLayers(a, t, sc);
        const int n = static_cast<int>(a.channels.size());
        for (int ci = 0; ci < n; ++ci) {
            if (ci == originIdx) continue;
            const UiAnimChannel& c = a.channels[static_cast<size_t>(ci)];
            if (in.controlLayers.contains(c.name)) continue; // posed onto an existing control instead
            const ChannelSample& s = samples[static_cast<size_t>(ci)];
            // A spawned layer exists only within its span of the timeline (base[4]..base[5], seconds):
            // a burst's squares vanish once they've flown out rather than parking on their last key.
            // A span that starts after it ends never spawns anything (grouping and control-only layers).
            if (t < c.base[4] || t > c.base[5]) continue;
            UiAnimElement el;
            el.layerName = c.name;
            el.alpha = std::clamp(s.alpha * origin.alpha, 0.0f, 1.0f);
            if (el.alpha <= 0.001f) continue;
            const Vec2 pos{origin.translation.x + s.translation.x * origin.scale.x,
                           origin.translation.y + s.translation.y * origin.scale.y};
            const Vec2 scl{s.scale.x * origin.scale.x * in.scale * in.animScale,
                           s.scale.y * origin.scale.y * in.scale * in.animScale};
            el.centre = {anchor.x + pos.x * k * in.animScale, anchor.y + pos.y * k * in.animScale};
            // Draw order: the command's layer, then the asset's channel order (earlier = on top).
            el.order = in.layer * 1000 + (n - ci) * 4 + (in.serial % 4);
            if (c.gated) {
                el.kind = UiAnimElement::Kind::Text;
                el.text = dataText(sc.data, c.gatedName);
                if (el.text.empty()) continue;
                el.font = c.gatedStr;
                el.alignment = c.gatedByte;
                el.shadow = c.gatedBool;
                // Font size: a scale of the default text height (1.65, 2.0, 12.02; every v1–v3 text is
                // 2.0, see the channel reader) — read here as 10 UI units = 30 canvas px per unit, which
                // puts the wallet's "00,000" (2.0) at its label's override_height 22. A few v5 slot
                // layers still carry 60 (canvas px, by their magnitude).
                const float fontPx = c.gatedFloat < 20.0f ? c.gatedFloat * 30.0f : c.gatedFloat;
                el.size = {0, fontPx * scl.y * k};
                dataColor(sc.data, a, c.hashedName, el.color);
            } else {
                el.size = {static_cast<float>(c.a) * scl.x * k, static_cast<float>(c.b) * scl.y * k};
                dataColor(sc.data, a, c.hashedName, el.color);
                if (s.custom) {
                    el.kind = UiAnimElement::Kind::Custom;
                    el.data = sc.data;
                } else {
                    el.kind = UiAnimElement::Kind::Image;
                    if (s.resource >= 0 && static_cast<size_t>(s.resource) < a.resources.size()) {
                        el.texture = a.resources[static_cast<size_t>(s.resource)];
                        std::replace(el.texture.begin(), el.texture.end(), '\\', '/'); // "textures\ui\ruby"
                    }
                    if (el.texture.empty()) continue;
                }
            }
            out.push_back(std::move(el));
        }
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const UiAnimElement& x, const UiAnimElement& y) { return x.order < y.order; });
}

void appendAnimElementDraws(const std::vector<UiAnimElement>& els, float screenW, int baseLayer,
                            const AnimLocalizeFn& localize, const AnimCustomFn& custom, const NineSliceMetaFn& nineMeta,
                            std::vector<UIDrawCmd>& out) {
    for (const UiAnimElement& el : els) {
        const int layer = baseLayer + 1 + std::max(0, el.order / 1000);
        switch (el.kind) {
        case UiAnimElement::Kind::Image: {
            UIDrawCmd c;
            c.kind = UICmdKind::Image;
            c.texture = el.texture;
            c.rect = {el.centre.x - el.size.x / 2, el.centre.y - el.size.y / 2, el.size.x, el.size.y, true};
            c.color = {el.color.x, el.color.y, el.color.z, el.color.w * el.alpha};
            c.bilinear = true; // the soft VFX sprites (glows, orbs, sparkles)
            std::vector<float> ns;
            if (nineMeta && nineMeta(el.texture, ns) && !ns.empty()) {
                c.kind = UICmdKind::Nineslice;
                c.nineslice = ninesliceMargins(ns);
                c.bilinear = false;
            }
            c.layer = layer;
            out.push_back(c);
            break;
        }
        case UiAnimElement::Kind::Text: {
            std::string text = el.text;
            if (localize && text.find('.') != std::string::npos && text.find(' ') == std::string::npos)
                text = localize(text); // loc keys (inventory.rarity.common, tappable_sequence.collected)
            const float fontPx = std::max(1.0f, el.size.y);
            const float boxW = screenW * 2.0f;
            UIDrawCmd t;
            t.kind = UICmdKind::Text;
            t.text = text;
            t.fontType = el.font; // unknown types fall back
            // Alignment byte: 1 = start at the anchor, 3 = centred on it.
            const bool centred = el.alignment == 3;
            t.rect = {centred ? el.centre.x - boxW / 2 : el.centre.x, el.centre.y - fontPx / 2, boxW, fontPx, true};
            t.alignment = centred ? 2 : 0;
            t.overrideHeight = static_cast<int>(std::lround(fontPx));
            t.color = {el.color.x, el.color.y, el.color.z, el.color.w * el.alpha};
            t.shadow = el.shadow; // the text's drop shadow
            t.layer = layer;
            out.push_back(t);
            break;
        }
        case UiAnimElement::Kind::Custom: {
            if (!custom) break;
            const size_t before = out.size();
            custom(el, {el.centre.x - el.size.x / 2, el.centre.y - el.size.y / 2, el.size.x, el.size.y, true}, out);
            for (size_t k = before; k < out.size(); ++k) out[k].layer = layer;
            break;
        }
        }
    }
}

} // namespace brera
