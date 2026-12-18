#include "brera/uianimation_asset.hpp"

#include "porta/binary_stream.hpp"

#include <algorithm>
#include <cmath>

namespace brera {

namespace {

bool isPrintable(uint8_t c) { return c >= 0x20 && c < 0x7f; }

std::string tryReadLenString(const uint8_t* p, std::size_t n, std::size_t pos, std::size_t maxLen = 64) {
    if (pos >= n) return {};
    uint8_t len = p[pos];
    if (len == 0 || len > maxLen || pos + 1 + len > n) return {};
    for (std::size_t i = 0; i < len; ++i)
        if (!isPrintable(p[pos + 1 + i])) return {};
    return std::string(reinterpret_cast<const char*>(p + pos + 1), len);
}

constexpr uint32_t kNone = 0xffffffffu;

// Clamp a 64-bit "handle/index" read to the 0xffffffff "none" sentinel: 0xfffffffe and above all mean none.
uint32_t clampHandle(uint64_t v) { return v >= 0xfffffffeull ? kNone : static_cast<uint32_t>(v); }

// Cubic bezier with endpoints 0..1 and the two control ordinates a1,a2, evaluated at parameter u.
float bezAxis(float a1, float a2, float u) {
    float v = 1.0f - u;
    return 3.0f * v * v * u * a1 + 3.0f * v * u * u * a2 + u * u * u;
}

// CSS-style cubic-bezier easing: given normalized time x in [0,1] and control points (x1,y1,x2,y2),
// solve bezierX(u)=x (Newton + clamp) then return bezierY(u). The eased fraction for a segment.
float cubicBezierEase(float x, const float b[4]) {
    if (x <= 0.0f) return 0.0f;
    if (x >= 1.0f) return 1.0f;
    float u = x; // good initial guess for near-linear curves
    for (int i = 0; i < 8; ++i) {
        float fx = bezAxis(b[0], b[2], u) - x;
        if (std::fabs(fx) < 1.0e-5f) break;
        float v = 1.0f - u;
        float d = 3.0f * v * v * b[0] + 6.0f * v * u * (b[2] - b[0]) + 3.0f * u * u * (1.0f - b[2]);
        if (std::fabs(d) < 1.0e-6f) break;
        u -= fx / d;
        u = std::clamp(u, 0.0f, 1.0f);
    }
    return bezAxis(b[1], b[3], u);
}

// Sample one numeric component of a group's keys at time t. `comp` is 0 (scalar/vec2.x) or 1 (vec2.y).
float sampleComponent(const UiAnimGroup& g, float t, int comp) {
    if (g.keys.empty()) return 0.0f;
    if (t <= g.keys.front().time) return g.keys.front().value[comp];
    if (t >= g.keys.back().time) return g.keys.back().value[comp];
    for (std::size_t i = 0; i + 1 < g.keys.size(); ++i) {
        const UiAnimKey& k0 = g.keys[i];
        const UiAnimKey& k1 = g.keys[i + 1];
        if (t >= k0.time && t <= k1.time) {
            float span = k1.time - k0.time;
            float local = span > 1.0e-6f ? (t - k0.time) / span : 0.0f;
            // The interp mode belongs to the segment FOLLOWING k0. 1 ⇒ cubic-bezier ease; any other
            // value ⇒ linear (the engine's non-bezier keys carry no tangents).
            float e = (k0.interp == 1 && k0.hasBezier) ? cubicBezierEase(local, k0.bezier) : local;
            return k0.value[comp] + (k1.value[comp] - k0.value[comp]) * e;
        }
    }
    return g.keys.back().value[comp];
}

} // namespace

float UiAnimGroup::sampleScalar(float t) const { return sampleComponent(*this, t, 0); }

void UiAnimGroup::sampleVec2(float t, float& x, float& y) const {
    x = sampleComponent(*this, t, 0);
    y = sampleComponent(*this, t, 1);
}

bool UiAnimChannel::sampleTranslation(float t, float& x, float& y) const {
    const UiAnimComponent& c = components[UA_Translation];
    if (!c.present || c.groupA >= groups.size()) return false;
    const UiAnimGroup& ga = groups[c.groupA];
    if (ga.kind == 1) {
        ga.sampleVec2(t, x, y); // one vec2 group (e.g. "Origin")
    } else {
        x = ga.sampleScalar(t);                                             // group a = x track
        y = (c.groupB < groups.size()) ? groups[c.groupB].sampleScalar(t) : 0.0f; // group b = y track
    }
    return true;
}

bool UiAnimChannel::sampleScale(float t, float& x, float& y) const {
    const UiAnimComponent& c = components[UA_Scale];
    if (!c.present || c.groupA >= groups.size()) return false;
    const UiAnimGroup& ga = groups[c.groupA];
    if (ga.kind == 1) {
        ga.sampleVec2(t, x, y);
    } else {
        x = ga.sampleScalar(t);
        y = (c.groupB < groups.size()) ? groups[c.groupB].sampleScalar(t) : x; // uniform if no y track
    }
    return true;
}

UiAnimSample UiAnimChannel::sample(float t) const {
    UiAnimSample s;
    s.hasTranslation = sampleTranslation(t, s.translation[0], s.translation[1]);
    s.hasScale = sampleScale(t, s.scale[0], s.scale[1]);
    return s;
}

float UiAnimChannel::translationRange(float duration) const {
    if (!components[UA_Translation].present) return 0.0f;
    float minX = 1e30f, maxX = -1e30f, minY = 1e30f, maxY = -1e30f;
    const int kSteps = 48;
    float dur = duration > 1.0e-6f ? duration : 1.0f;
    for (int i = 0; i <= kSteps; ++i) {
        float t = dur * static_cast<float>(i) / static_cast<float>(kSteps), x = 0, y = 0;
        if (!sampleTranslation(t, x, y)) return 0.0f;
        minX = std::min(minX, x);
        maxX = std::max(maxX, x);
        minY = std::min(minY, y);
        maxY = std::max(maxY, y);
    }
    return std::max(maxX - minX, maxY - minY);
}

int UiAnimationAsset::mostTranslatedChannel() const {
    int best = -1;
    float bestRange = 0.5f; // require at least a half-pixel of motion to count
    for (std::size_t i = 0; i < channels.size(); ++i) {
        float r = channels[i].translationRange(duration);
        if (r > bestRange) {
            bestRange = r;
            best = static_cast<int>(i);
        }
    }
    return best;
}

int UiAnimationAsset::channelByName(const std::string& layer) const {
    for (std::size_t i = 0; i < channels.size(); ++i)
        if (channels[i].name == layer) return static_cast<int>(i);
    return -1;
}

namespace {

// Read one keyframe leaf for a group of value-kind `kind` at format `version`.
UiAnimKey readKey(porta::ReadOnlyBinaryStream& s, uint8_t kind, uint32_t version) {
    UiAnimKey k;
    k.time = s.getFloat();
    bool readValueByKind = true;
    if (version >= 3) {
        k.flag = s.getByte();
        if (k.flag & 1) {               // value is a MoLang expression handle
            k.handle = s.getUnsignedVarInt();
            k.isHandle = true;
            readValueByKind = false;
        }
    }
    if (readValueByKind) {
        if (kind == 2) {
            k.handle = s.getUnsignedVarInt();
            k.isHandle = true;
        } else if (kind == 1) {
            k.value[0] = s.getFloat();
            k.value[1] = s.getFloat();
        } else {
            k.value[0] = s.getFloat();
        } // kind 0
    }
    k.interp = s.getByte();
    if (k.interp == 1) {
        k.hasBezier = true;
        for (float& f : k.bezier) f = s.getFloat();
    }
    return k;
}

// Read the keyframe-group vector (→ group).
void readGroups(porta::ReadOnlyBinaryStream& s, uint32_t version, std::vector<UiAnimGroup>& out) {
    uint32_t n = s.getUnsignedVarInt();
    if (n > 100000) return; // guard against a mis-parse
    out.reserve(n);
    for (uint32_t g = 0; g < n && !s.overflowed(); ++g) {
        UiAnimGroup grp;
        grp.kind = s.getByte();
        uint32_t keyCount = s.getUnsignedVarInt();
        if (keyCount > 100000) return;
        grp.keys.reserve(keyCount);
        for (uint32_t k = 0; k < keyCount && !s.overflowed(); ++k) grp.keys.push_back(readKey(s, grp.kind, version));
        out.push_back(std::move(grp));
    }
}

// Read one channel. `version` gates the parent-index and component-pair encodings.
UiAnimChannel readChannel(porta::ReadOnlyBinaryStream& s, uint32_t version) {
    UiAnimChannel c;
    c.name = s.getString();
    // Both encodings are var-ints; the wide one stores "no parent" as all ones.
    const uint64_t parentIndex = (version < 5) ? s.getUnsignedVarInt64() : s.getUnsignedVarInt();
    c.parentIndex = parentIndex < kUiAnimNoParent ? static_cast<uint32_t>(parentIndex) : kUiAnimNoParent;
    c.a = s.getUnsignedInt();
    c.b = s.getUnsignedInt();
    for (float& f : c.base) f = s.getFloat();
    c.hashedName = s.getString();          // the hashed name's string
    c.gated = s.getBool();
    if (c.gated) {
        c.gatedName = s.getString();
        c.gatedStr = s.getString();
        c.gatedFloat = s.getFloat();
        c.gatedByte = s.getByte();
        // v4+ reads the text's drop-shadow flag; older assets get none to read, and the reader then
        // overwrites the size it just read with 2.0 and turns the shadow on: every
        // v1–v3 text renders at 2.0, whatever its authored 60 / 90 / 120.
        if (version >= 4) {
            c.gatedBool = s.getBool();
        } else {
            c.gatedFloat = 2.0f;
            c.gatedBool = true;
        }
    }
    c.componentMask = s.getByte();
    for (int bit = 0; bit < UA_PropCount; ++bit) {
        if ((c.componentMask >> bit) & 1) {
            uint64_t ga, gb;
            if (version < 5) {
                ga = s.getUnsignedInt64();
                gb = s.getUnsignedInt64();
            } else {
                ga = s.getUnsignedInt();
                gb = s.getUnsignedInt();
            }
            c.components[bit].present = true;
            c.components[bit].groupA = clampHandle(ga);
            c.components[bit].groupB = clampHandle(gb);
        }
    }
    readGroups(s, version, c.groups);
    return c;
}

} // namespace

const UiAnimState* UiAnimationAsset::stateByName(const std::string& n) const {
    for (const UiAnimState& s : states)
        if (s.name == n) return &s;
    return nullptr;
}

bool UiAnimationAsset::blobDefaultU32(const std::string& member, uint32_t& out) const {
    for (const BlobMember& m : blobMembers) {
        if (m.name != member) continue;
        if (static_cast<std::size_t>(m.offset) + 4 > blobDefaults.size()) return false;
        const uint8_t* p = blobDefaults.data() + m.offset;
        out = static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
              (static_cast<uint32_t>(p[3]) << 24);
        return true;
    }
    return false;
}

UiAnimationAsset parseUiAnimation(const uint8_t* data, std::size_t size) {
    UiAnimationAsset a;
    porta::ReadOnlyBinaryStream in(data, size);
    a.version = in.getUnsignedInt();      // offset 0 — THE version
    a.subId = in.getUnsignedInt();        // offset 4 (0x465)
    uint32_t magic = in.getUnsignedInt(); // offset 8 — the invariant
    a.duration = in.getFloat();           // offset 12
    if (in.overflowed() || magic != kUiAnimMagic) return a;
    a.valid = true;

    // Section 1 — the channel vector (var-int count + per-channel).
    uint32_t channelCount = in.getUnsignedVarInt();
    if (channelCount <= 100000) {
        a.channels.reserve(channelCount);
        for (uint32_t i = 0; i < channelCount && !in.overflowed(); ++i) {
            UiAnimChannel c = readChannel(in, a.version);
            if (in.overflowed()) break; // partial channel — drop it
            a.channels.push_back(std::move(c));
        }
    }

    // Section 2 — named states (var-int count + {string name, float start, float duration}); it
    // follows the last channel directly. Validated across every shipped asset (anim_tests).
    if (!in.overflowed() && a.channels.size() == channelCount) {
        uint32_t stateCount = in.getUnsignedVarInt();
        for (uint32_t i = 0; i < stateCount && i < 1000 && !in.overflowed(); ++i) {
            UiAnimState s;
            s.name = in.getString();
            s.start = in.getFloat();
            s.duration = in.getFloat();
            if (in.overflowed()) break;
            a.states.push_back(std::move(s));
        }
    }

    // Sections 3 (resource strings) and 4 (data parameter names —
    // only when version > 2): each a var-int count + one string per element.
    if (!in.overflowed() && a.channels.size() == channelCount) {
        auto readStrings = [&](std::vector<std::string>& out) {
            uint32_t n = in.getUnsignedVarInt();
            for (uint32_t i = 0; i < n && i < 10000 && !in.overflowed(); ++i) out.push_back(in.getString());
        };
        readStrings(a.resources);
        if (a.version > 2) readStrings(a.variables);
        a.sectionsComplete = !in.overflowed();
    }

    // The typed-blob header: a u32, then five var-int-counted vectors — types
    // ({var-int, var-int}), member names (strings), member types (bytes), member offsets (var-ints) and
    // the default data (bytes). Version 2 files carry it too (they only lack section 4); version 1 files end
    // in a lone string instead.
    if (a.sectionsComplete && a.version >= 2) {
        in.getUnsignedInt();
        const uint32_t types = in.getUnsignedVarInt();
        for (uint32_t i = 0; i < types && i < 10000 && !in.overflowed(); ++i) {
            in.getUnsignedVarInt();
            in.getUnsignedVarInt();
        }
        std::vector<UiAnimationAsset::BlobMember> members(std::min<uint32_t>(in.getUnsignedVarInt(), 10000));
        for (auto& m : members) m.name = in.getString();
        const uint32_t nTypes = in.getUnsignedVarInt();
        for (uint32_t i = 0; i < nTypes && i < 10000 && !in.overflowed(); ++i) {
            const uint8_t t = in.getByte();
            if (i < members.size()) members[i].type = t;
        }
        const uint32_t nOffsets = in.getUnsignedVarInt();
        for (uint32_t i = 0; i < nOffsets && i < 10000 && !in.overflowed(); ++i) {
            const uint32_t o = in.getUnsignedVarInt();
            if (i < members.size()) members[i].offset = o;
        }
        const uint32_t nData = in.getUnsignedVarInt();
        std::vector<uint8_t> defaults;
        for (uint32_t i = 0; i < nData && i < (1u << 20) && !in.overflowed(); ++i) defaults.push_back(in.getByte());
        if (!in.overflowed()) {
            a.blobMembers = std::move(members);
            a.blobDefaults = std::move(defaults);
        }
    }

    // Harvest every length-prefixed string in the asset (identity + targets + state/variable names).
    // Scanning the whole buffer is robust and independent of the exact state/variable section layout.
    for (std::size_t i = 16; i < size;) {
        std::string s = tryReadLenString(data, size, i);
        if (!s.empty()) {
            a.strings.push_back(s);
            i += 1 + s.size();
        } else {
            ++i;
        }
    }
    if (!a.channels.empty()) a.name = a.channels.front().name;
    else if (!a.strings.empty()) a.name = a.strings.front();
    return a;
}

} // namespace brera
