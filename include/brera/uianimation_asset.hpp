// `.uianimation` binary asset parser + keyframe sampler.
//
// The compiled animation assets that UI sequences reference by `animation_name`
// (ui/animation/assets/<name>.uianimation;). An asset is a serialized
// timeline. The channel + nested keyframe-group format is
// validated against all 162 shipped assets (versions 1–5).
//
// Layout (header is int32 VERSION, int32 subId(0x465), int32 MAGIC(0x984 invariant), float
// duration; then a var-int-counted channel vector; then states/vars + a blob header we don't need):
//   channel = layer name, parent layer index (version<5 var-int64 else var-int32), 2×u32, 6 base floats, a
//     hashed name,
//     a gated sub-block, a component bitmask (bits 0..6), per set bit a {groupA,groupB} index pair
//     (version<5 u64×2 else u32×2), then the keyframe-group vector.
//   group  = value-kind byte (0=scalar, 1=vec2, 2=handle) + a var-int-counted key vector.
//   key    = float time, (v>=3) a flag byte (bit0 ⇒ value is a MoLang expr handle var-int), else the
//     value by kind, then a u8 interp (1 ⇒ 4 cubic-bezier tangent floats follow).
//
// Property types (which bit = which transform aspect):
// bit0 = translation (vec2), bit1 = scale (vec2). Bits 2..6
// are additional scalar/handle properties (one is alpha) whose
// mapping isn't known yet, so they are parsed but not applied.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace brera {

// One keyframe (leaf).
struct UiAnimKey {
    float time = 0.0f;
    uint8_t flag = 0;            // version>=3 per-key flag: bit0 ⇒ the value comes from the
                      // command's data blob (`handle` indexes UiAnimationAsset::variables); bit1 ⇒
                      // it is in screen pixels → convert to centred canvas units; bit2 ⇒ add the
                      // previous key's value
    bool isHandle = false; // value is a MoLang expression handle (var-int), not numeric
    uint32_t handle = 0; // the handle, when isHandle
    float value[2] = {0, 0}; // scalar in [0]; vec2 in [0],[1] (by the group's kind)
    uint8_t interp = 0; // interpolation mode; 1 ⇒ cubic bezier (bezier[] valid)
    bool hasBezier = false;
    float bezier[4] = {0, 0, 0, 0}; // cubic-bezier ease control points (x1,y1,x2,y2) for this segment
};

// One keyframe group: a value-kind + its keys. A channel component references a
// group by index; sampling a group at time t linearly interpolates (or cubic-bezier eases) its keys.
struct UiAnimGroup {
    uint8_t kind = 0; // 0 = scalar (1 float), 1 = vec2 (2 floats), 2 = handle
    std::vector<UiAnimKey> keys;

    float sampleScalar(float t) const; // value[0]
    void sampleVec2(float t, float& x, float& y) const; // value[0], value[1]
};

// One channel component slot (a set bit in the channel mask): up to two keyframe-group indices.
struct UiAnimComponent {
    bool present = false;
    uint32_t groupA = 0xffffffffu; // primary keyframe-group index (0xffffffff = none)
    uint32_t groupB = 0xffffffffu; // secondary group index (translation y when a is x, else none)
};

// A transform sampled from a channel at one instant. Translation/scale are the CONFIRMED properties
// (properties 0/1); rotation is left at identity (its bit isn't known, so not sampled/applied).
struct UiAnimSample {
    float translation[2] = {0, 0};
    float scale[2] = {1, 1};
    bool hasTranslation = false;
    bool hasScale = false;
};

// Property bits whose meaning is confirmed from the consumer.
enum UiAnimProperty { UA_Translation = 0, UA_Scale = 1, UA_PropCount = 7 };

// A channel's parent index when the layer stands on its own.
inline constexpr uint32_t kUiAnimNoParent = 0xffffffffu;

// One animation channel — a named target layer with a base transform and per-component keyframe
// groups. Decoded faithfully; verified across all shipped assets.
struct UiAnimChannel {
    std::string name; // target layer ("Origin", "Tappable_Reward", "text", …)
    uint32_t parentIndex = kUiAnimNoParent; // index of the earlier layer this one is transformed by
    uint32_t a = 0, b = 0; // two u32 fields after the id (100/100 or 256/256 in samples)
    float base[6] = {0, 0, 0, 0, 0, 0}; // base transform [ax, ay, w, h, ?, ?]
    std::string hashedName; // hashed name (its string; "" = none)
    bool gated = false; // the getBool-gated sub-block was present
    std::string gatedName, gatedStr; // its hashed name + string
    float gatedFloat = 0.0f;
    uint8_t gatedByte = 0;
    bool gatedBool = false; // a text's drop shadow
    uint8_t componentMask = 0; // bits 0..6 = which of 7 properties animate
    UiAnimComponent components[UA_PropCount];
    std::vector<UiAnimGroup> groups; // the keyframe-group pool

    // Sample property 0 (translation) / 1 (scale) at time t. Returns false if that property is
    // not animated on this channel (caller leaves the identity value).
    bool sampleTranslation(float t, float& x, float& y) const;
    bool sampleScale(float t, float& x, float& y) const;
    UiAnimSample sample(float t) const;

    // Peak-to-peak magnitude of this channel's translation over [0,duration] — used to pick the
    // most visibly-moving channel for a demo. 0 if translation isn't animated.
    float translationRange(float duration) const;
};

// One named animation state (section 2, 0x20 B element): a span of the timeline. A zero-duration
// state is a static pose sampled at `start` ("Deselected", "Selected"); a non-zero one is a
// transition played from `start` to `start + duration` ("Select", "Deselect"). Controller states
// (ui/animation/controllers/*.json) name these by their "animation" field.
struct UiAnimState {
    std::string name;
    float start = 0.0f;
    float duration = 0.0f;
};

struct UiAnimationAsset {
    bool valid = false; // the constant magic matched and the header parsed
    uint32_t version = 0; // int32 #1 — THE version; gates field encodings (1..5 shipped)
    uint32_t subId = 0; // int32 #2 = the authoring canvas WIDTH in px (0x465 = 1125, iPhone X); the
                        // invariant "magic" int32 #3 (0x984 = 2436) is its HEIGHT — the sampler is
                        // handed both
    float duration = 0.0f; // the header float (animation length, seconds)
    std::string name; // the asset's identifying name (channel 0's layer, else first string)

    std::vector<UiAnimChannel> channels; // section 1 — fully decoded
    std::vector<UiAnimState> states; // section 2 — named timeline spans
    std::vector<std::string> resources; // section 3 — resource strings (textures) a literal kind-2
                                        //   handle indexes (a layer name → its texture)
    std::vector<std::string> variables; // section 4 (version > 2) — data parameter names a data
                                        //   handle (key flag bit0) indexes (Fly_Position, …)
    bool sectionsComplete = false; // section 3 (and section 4) parsed without overflow
    // The trailing typed-blob header: the asset's data
    // parameters with their types, blob offsets and default values — what a command's `data` falls
    // back to for a member it doesn't set ("level_up_text Color" defaults to 0xFFFFEFAC, the pale
    // yellow of the level-up title, which level_up_sequence.js never passes).
    struct BlobMember {
        std::string name;
        uint8_t type = 0; // 0x08 = a 4-byte value (ARGB colour), 0x18 = a string, …
        uint32_t offset = 0; // into blobDefaults
    };
    std::vector<BlobMember> blobMembers;
    std::vector<uint8_t> blobDefaults;
    // The default of a 4-byte member (little-endian), if the header has one.
    bool blobDefaultU32(const std::string& member, uint32_t& out) const;
    std::vector<std::string> strings; // every length-prefixed string, in order (identity/targets)

    std::size_t channelCount() const { return channels.size(); }
    // Index of the channel with the largest translation range, or -1 if none animate translation.
    int mostTranslatedChannel() const;
    // First channel whose layer name == `layer`, or -1.
    int channelByName(const std::string& layer) const;
    // The state named `name`, or null.
    const UiAnimState* stateByName(const std::string& name) const;
};

// Parse a `.uianimation` byte buffer. On a bad magic / truncation returns {valid=false} (and
// whatever channels decoded before the truncation).
UiAnimationAsset parseUiAnimation(const uint8_t* data, std::size_t size);

// int32 #3 is the invariant magic we validate.
inline constexpr uint32_t kUiAnimMagic = 0x00000984;

} // namespace brera
