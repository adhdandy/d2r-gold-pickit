// Walking gold-only build. Native pickup contracts adapted from RuffnecKk Auto Pickup.
#include <D2RLPlugin/api.h>
#include <Windows.h>
#include "gold/engine.hpp"
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <thread>

namespace RuffnecKk::AutoPickup {
namespace {
const D2RL::PluginContext* Context{};
std::uint8_t* Base{};
const D2RL::ThreadServiceV1* Threads{};
const D2RL::LifecycleServiceV1* Lifecycle{};
std::array<D2RL::Lifecycle::ListenerHandle, 3> Listeners{};
std::atomic<bool> Active{}, PollQueued{}, StopWorker{};
std::atomic<std::uint32_t> PlayerId{UINT32_MAX};
std::atomic<std::uint64_t> LastScan{}, Scans{}, QueueFailures{}, NullGame{};
std::thread Worker;
constexpr std::uint32_t WalkingRange = 4;
constexpr std::uint64_t ScanIntervalMs = 100;
constexpr std::uintptr_t ClientGameGlobalRva = 0x2A9E020;
constexpr D2RL::PluginInfo Info{
    .infoSize = D2RL::PluginInfoSize, .apiVersion = D2RL_PLUGIN_API_VERSION,
    .id = "gold-pickit", .name = "D2R Gold Pickit", .version = "1.0.5",
    .author = "adhdandy",
    .description = "Automatic gold pickup while walking.",
    .flags = D2RL::PluginFlags::Shared | D2RL::PluginFlags::NativeHooks,
};

void __cdecl PollTick(const D2RL::PluginContext*, void*) noexcept;
void QueuePoll() noexcept {
    if (!Threads || !Context) return;
    if (PollQueued.exchange(true)) return;
    if (Threads->runOnGameThread(Context, PollTick, nullptr) != D2RL::Threads::Result::Success) {
        PollQueued.store(false);
        QueueFailures.fetch_add(1, std::memory_order_relaxed);
    }
}
void __cdecl PollTick(const D2RL::PluginContext* context, void*) noexcept {
    PollQueued.store(false);
    if (context != Context || !Active.load()) return;
    const auto now = GetTickCount64();
    if (now - LastScan.load() >= ScanIntervalMs) {
        LastScan.store(now);
        auto* game = *reinterpret_cast<void**>(Base + ClientGameGlobalRva);
        const auto playerId = PlayerId.load();
        if (game && playerId != UINT32_MAX) {
            Scans.fetch_add(1, std::memory_order_relaxed);
            if (!Reimagined::WalkingGoldPickup::WalkingGoldScan(game, playerId, WalkingRange))
                NullGame.fetch_add(1, std::memory_order_relaxed);
        } else {
            const auto n = NullGame.fetch_add(1, std::memory_order_relaxed) + 1;
            if (Context && n <= 3) {
                char message[160]{};
                std::snprintf(message, sizeof(message), "GoldPickit: game pointer unavailable; game=%p playerId=%u.", game, playerId);
                Context->LogInfo(message);
            }
        }
    }
}
void WorkerLoop() noexcept {
    while (!StopWorker.load()) {
        Sleep(50);
        if (Active.load()) QueuePoll();
    }
}
void __cdecl OnSessionEvent(const D2RL::PluginContext*, const D2RL::Lifecycle::GameplayEvent* event, void*) noexcept {
    if (!D2RL::Lifecycle::HasGameplayEventField(event, D2RL::Lifecycle::GameplayEventRequiredSize)) return;
    Reimagined::WalkingGoldPickup::ResetSession();
    if (event->kind == D2RL::Lifecycle::GameplayEventKind::GameLeft) {
        Active.store(false);
        PlayerId.store(UINT32_MAX);
        return;
    }
    if (event->playerId != UINT32_MAX) PlayerId.store(event->playerId);
    Active.store(true);
    PollQueued.store(false);
    if (Context) {
        char message[160]{};
        std::snprintf(message, sizeof(message), "GoldPickit: session active; playerId=%u.", event->playerId);
        Context->LogInfo(message);
    }
    QueuePoll();
}
auto Status(D2R::Game::Client*, const D2RL::ConsoleCommandContext* command, void*) noexcept -> D2RL::ConsoleCommandResult {
    if (!command || !command->plugin) return D2RL::ConsoleCommandResult::Failed;
    char message[384]{};
    std::snprintf(message, sizeof(message), "D2R Gold Pickit 1.0.5: walking-range=%u; scans=%llu; null-game=%llu; queue-failures=%llu.",
        WalkingRange, static_cast<unsigned long long>(Scans.load()),
        static_cast<unsigned long long>(NullGame.load()),
        static_cast<unsigned long long>(QueueFailures.load()));
    command->plugin->WriteConsoleMessage(message); return D2RL::ConsoleCommandResult::Handled;
}
void StopServices() noexcept {
    Active.store(false);
    StopWorker.store(true);
    if (Worker.joinable()) Worker.join();
    if (Lifecycle && Context) for (auto& handle : Listeners) {
        if (handle) Lifecycle->unregisterGameplayEventListener(Context, handle);
        handle = 0;
    }
    Lifecycle = nullptr; Threads = nullptr;
    PollQueued.store(false);
    LastScan.store(0); Scans.store(0); QueueFailures.store(0); NullGame.store(0);
    PlayerId.store(UINT32_MAX);
}
void ResetRuntime() noexcept {
    StopServices();
    Reimagined::WalkingGoldPickup::Stop();
}
}
D2RL_PLUGIN_EXPORT auto D2RLoaderGetPluginInfo() noexcept -> const D2RL::PluginInfo* { return &Info; }
D2RL_PLUGIN_EXPORT auto D2RLoaderLoadPlugin(const D2RL::PluginContext* context) noexcept -> bool {
    if (!D2RL::HasContext(context) || context->apiVersion < D2RL_PLUGIN_API_VERSION) return false;
    Context = context; Base = reinterpret_cast<std::uint8_t*>(context->exeBase); ResetRuntime();
    if (!Base) return false;
    if (!Reimagined::WalkingGoldPickup::Start(context)) {
        context->LogError("GoldPickit: gold collector compatibility check failed; no hooks installed."); return false;
    }
    if (context->QueryService(D2RL::ServiceId::Thread, D2RL::ThreadServiceV1Version, &Threads) != D2RL::ServiceQueryResult::Success
        || !D2RL::HasThreadServiceV1Field(Threads, D2RL::ThreadServiceV1RequiredSize) || !Threads->runOnGameThread
        || context->QueryService(D2RL::ServiceId::Lifecycle, D2RL::LifecycleServiceV1Version, &Lifecycle) != D2RL::ServiceQueryResult::Success
        || !D2RL::HasLifecycleServiceV1Field(Lifecycle, D2RL::LifecycleServiceV1RequiredSize)
        || !Lifecycle->registerGameplayEventListener || !Lifecycle->unregisterGameplayEventListener) {
        context->LogError("GoldPickit: game-thread and session-event services required.");
        Threads = nullptr; Lifecycle = nullptr; Reimagined::WalkingGoldPickup::Stop(); return false;
    }
    constexpr std::array kinds{D2RL::Lifecycle::GameplayEventKind::GameJoined,
        D2RL::Lifecycle::GameplayEventKind::GameLeft, D2RL::Lifecycle::GameplayEventKind::LocalPlayerReady};
    for (std::size_t i = 0; i < kinds.size(); ++i) {
        const D2RL::Lifecycle::GameplayEventListener listener{D2RL::Lifecycle::GameplayEventListenerSize, 0, kinds[i], 0, OnSessionEvent, nullptr};
        if (Lifecycle->registerGameplayEventListener(Context, &listener, &Listeners[i]) != D2RL::Lifecycle::Result::Success) {
            ResetRuntime(); context->LogError("GoldPickit: session subscription failed."); return false;
        }
    }
    StopWorker.store(false);
    Worker = std::thread(WorkerLoop);
    if (!context->RegisterConsoleCommand("gold-pickup", Status, "Show gold pickup counters."))
        context->LogWarn("GoldPickit: status command unavailable.");
    context->LogInfo("D2R Gold Pickit 1.0.5 active; polling gold pickup.");
    return true;
}
D2RL_PLUGIN_EXPORT void D2RLoaderUnloadPlugin() noexcept { ResetRuntime(); Base = nullptr; Context = nullptr; }
}
