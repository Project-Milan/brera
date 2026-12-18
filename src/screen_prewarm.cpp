#include "brera/screen_prewarm.hpp"

#include "brera/log.hpp"
#include "porta/thread_name.hpp"

#include "brera/resolver.hpp"

#include <set>
#include <utility>

namespace brera {

namespace {

// Literal texture paths in a resolved tree (bound "#…" textures are only known per frame).
void collectTextures(const UIResolvedDef& d, std::set<std::string>& out) {
    if (d.props.is_object()) {
        auto it = d.props.find("texture");
        if (it != d.props.end() && it->is_string()) {
            const std::string& t = it->get_ref<const std::string&>();
            if (!t.empty() && t[0] != '#' && t[0] != '$') out.insert(t);
        }
    }
    for (const auto& ch : d.children) collectTextures(ch, out);
}

} // namespace

ScreenPrewarm::ScreenPrewarm(const UiDocument& doc, std::vector<std::string> screens,
                             std::function<void(const std::string&)> warmTexture,
                             std::map<std::string, nlohmann::json> vars)
    : mDoc(doc), mWarmTexture(std::move(warmTexture)), mVars(std::move(vars)) {
    mWorker =
        std::jthread([this, list = std::move(screens)](std::stop_token stop) mutable { run(stop, std::move(list)); });
}

ScreenPrewarm::~ScreenPrewarm() = default; // the jthread requests the stop and joins

void ScreenPrewarm::run(std::stop_token stop, std::vector<std::string> screens) {
    porta::setThreadName("ui-prewarm");
    UiResolver resolver(mDoc); // per-thread: the resolver caches merged defs internally
    for (const std::string& name : screens) {
        if (stop.stop_requested()) return;
        std::set<std::string> textures;
        try {
            UIResolvedDef def = resolver.resolveWithVars(name, mVars);
            if (mWarmTexture) collectTextures(def, textures);
            std::lock_guard<std::mutex> lock(mMutex);
            mReady.emplace(name, std::move(def));
        } catch (...) {
            PORTA_DEBUG(kLog, "prewarm: {} did not resolve; opening it reports why", name);
        }
        for (const std::string& t : textures) {
            if (stop.stop_requested()) return;
            mWarmTexture(t);
        }
    }
    mFinished = true;
}

std::optional<UIResolvedDef> ScreenPrewarm::take(const std::string& screen) {
    std::lock_guard<std::mutex> lock(mMutex);
    auto it = mReady.find(screen);
    if (it == mReady.end()) return std::nullopt;
    UIResolvedDef def = std::move(it->second);
    mReady.erase(it);
    return def;
}

bool ScreenPrewarm::ready(const std::string& screen) {
    std::lock_guard<std::mutex> lock(mMutex);
    return mReady.contains(screen);
}

void ScreenPrewarm::wait() {
    if (mWorker.joinable()) mWorker.join();
}

} // namespace brera
