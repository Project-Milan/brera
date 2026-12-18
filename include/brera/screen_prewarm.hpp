// Background pre-resolution of the screens the player can navigate to. Resolving a screen is the
// one expensive step of a first visit (UiResolver::resolve: ~15ms for the making hub, ~150ms for the
// persona profile), and it is pure — the document is immutable after boot — so a worker thread with
// its OWN UiResolver resolves the nav targets right after boot, and pushScreen takes the ready def
// instead of stalling the transition. Anything not (yet) prewarmed still resolves synchronously.
// The worker also hands each resolved screen's literal `texture` paths to a warm-up callback, so
// their decode happens off the main thread too (the first frame of a new screen otherwise decodes
// every new texture inline).
#pragma once
#include "brera/document.hpp"
#include "brera/types.hpp"
#include "porta/lifetime.hpp"

#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

namespace brera {

class ScreenPrewarm {
public:
    // Starts resolving `screens` (in order) on a worker thread, each with the variables `vars`
    // (UiResolver::resolveWithVars; empty for plain resolve). `doc` must outlive this object and not
    // change while it runs. `warmTexture`, if set, is called on the worker for each distinct static
    // texture of a resolved screen; it must be thread-safe.
    ScreenPrewarm(const UiDocument& doc PORTA_LIFETIMEBOUND, std::vector<std::string> screens,
                  std::function<void(const std::string&)> warmTexture = {},
                  std::map<std::string, nlohmann::json> vars = {});
    ~ScreenPrewarm(); // stops after the screen in progress and joins

    ScreenPrewarm(const ScreenPrewarm&) = delete;
    ScreenPrewarm& operator=(const ScreenPrewarm&) = delete;

    // The prewarmed def for `screen`, moved out (each is handed over once); nullopt if it is not
    // resolved yet or not in the list.
    std::optional<UIResolvedDef> take(const std::string& screen);
    // `screen` is resolved and not taken yet (take would hand it over).
    bool ready(const std::string& screen);

    // Block until the worker has finished the whole list (tests).
    void wait();
    // The worker has finished the whole list.
    bool finished() const { return mFinished; }

private:
    void run(std::stop_token stop, std::vector<std::string> screens);

    const UiDocument& mDoc;
    std::function<void(const std::string&)> mWarmTexture;
    const std::map<std::string, nlohmann::json> mVars;
    std::mutex mMutex;
    std::map<std::string, UIResolvedDef> mReady;
    std::atomic<bool> mFinished{false};
    std::jthread mWorker; // last: destroyed (stopped, joined) before what it uses
};

} // namespace brera
