#pragma once
// Walking gold collector. Native signatures adapted from RuffnecKk Auto Pickup.
#include <D2RLPlugin/api.h>
#include <Windows.h>
#include "../compatibility.hpp"
#include <array>
#include <algorithm>
#include <atomic>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include "native.hpp"

namespace Reimagined::WalkingGoldPickup {
namespace {
std::recursive_mutex RuntimeMutex;
const D2RL::PluginContext* Context{};
std::uint8_t* Base{};
GetUnitRoomFn GetUnitRoom{};
GetServerUnitFn GetServerUnit{};
GetRoomNeighboursFn GetRoomNeighbours{};
UnitFn GetRoomFirstUnit{}, GetNextUnit{};
UnitIntFn UnitType{}, UnitId{}, UnitMode{};
UnitPairFn UnitDistance{};
CollisionFn UnitCollision{};
PickupFn Pickup{};
GetItemCodeFn GetItemCode{};
struct CooldownSlot { bool used{}; std::uint32_t player{}; std::uint64_t retryAt{}; };
std::array<CooldownSlot, 32> Cooldowns{};
std::mutex CooldownMutex;
constexpr std::uint64_t RetryDelayMs = 1000;
constexpr std::size_t MaxCandidates = 64;
struct RuntimeMetrics {
    std::atomic<std::uint64_t> goldScans{}, goldAttempts{}, goldPicked{}, goldCooldownSkips{};
} Metrics;
std::atomic<std::uint64_t> DiagnosticMessages{};
template<class F> auto At(std::uintptr_t rva) noexcept -> F { return reinterpret_cast<F>(Base + rva); }
auto ShouldLogDiagnostic() noexcept -> bool {
    if (!Context) return false;
    const auto n = DiagnosticMessages.fetch_add(1, std::memory_order_relaxed) + 1;
    return n <= 8 || n % 100 == 0;
}
auto Ready(std::uint32_t player, std::uint64_t now) noexcept -> bool {
    std::lock_guard lock(CooldownMutex);
    for (auto& slot : Cooldowns)
        if (slot.used && slot.player == player) return now >= slot.retryAt;
    return true;
}
void Backoff(std::uint32_t player, std::uint64_t now) noexcept {
    std::lock_guard lock(CooldownMutex);
    CooldownSlot* selected{};
    for (auto& slot : Cooldowns) if (slot.used && slot.player == player) { selected = &slot; break; }
    if (!selected) for (auto& slot : Cooldowns) if (!slot.used) { selected = &slot; break; }
    if (!selected) selected = &Cooldowns[0];
    *selected = {true, player, now + RetryDelayMs};
}
void ResetCooldowns() noexcept {
    std::lock_guard lock(CooldownMutex);
    Cooldowns = {};
}
void ScanGold(void* player, std::uint32_t range, std::uint64_t now) noexcept {
    if (!range || !player) return;
    __try {
        if (UnitType(player) != 0) return;
        const auto playerId = UnitId(player);
        if (!Ready(playerId, now)) {
            Metrics.goldCooldownSkips.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        auto* room = GetUnitRoom(player);
        if (!room) return;
        void** buckets{}; std::uint32_t count{}; GetRoomNeighbours(room, &buckets, &count);
        if (!buckets || !count || count > 4096) return;
        struct Candidate { std::int32_t distance; std::uint32_t id; };
        std::array<Candidate, MaxCandidates> candidates{};
        std::size_t candidateCount{};
        std::size_t visited{};
        std::uint32_t goldSeen{}, withinRange{}, blocked{};
        // Packed lowercase "gld " matches the native item-code representation.
        constexpr std::uint32_t GoldCode = 0x20646C67;
        for (std::uint32_t i = 0; i < count; ++i) for (void* unit = GetRoomFirstUnit(buckets[i]); unit; unit = GetNextUnit(unit)) {
            if (++visited > 262144) return;
            if (UnitType(unit) != ItemType || UnitMode(unit) != GroundMode || GetItemCode(unit) != GoldCode) continue;
            ++goldSeen;
            const auto distance = UnitDistance(player, unit);
            if (distance < 0 || static_cast<std::uint32_t>(distance) > range) continue;
            ++withinRange;
            if (UnitCollision(player, unit, PickupCollisionMask) != 0) { ++blocked; continue; }
            const auto id = UnitId(unit);
            if (id == UINT32_MAX) continue;
            if (candidateCount < candidates.size()) {
                candidates[candidateCount++] = {distance, id};
            } else {
                std::size_t worst{};
                for (std::size_t j = 1; j < candidateCount; ++j)
                    if (candidates[j].distance > candidates[worst].distance) worst = j;
                if (distance < candidates[worst].distance) candidates[worst] = {distance, id};
            }
        }
        std::sort(candidates.begin(), candidates.begin() + candidateCount,
            [](const Candidate& a, const Candidate& b) { return a.distance < b.distance; });
        std::uint32_t pickedCount{};
        for (std::size_t i = 0; i < candidateCount; ++i) {
            if (!Ready(playerId, now)) break;
            Metrics.goldAttempts.fetch_add(1, std::memory_order_relaxed);
            if (!Pickup(player, candidates[i].id, true, range, true, false)) {
                Backoff(playerId, now);
                break;
            }
            ++pickedCount;
            Metrics.goldPicked.fetch_add(1, std::memory_order_relaxed);
        }
        const auto scan = Metrics.goldScans.fetch_add(1, std::memory_order_relaxed) + 1;
        if (Context && (scan <= 8 || scan % 100 == 0 || pickedCount)) {
            char message[256]{};
            std::snprintf(message, sizeof(message), "GoldPickit: gold scan=%llu; rooms=%u; seen=%u; near=%u; blocked=%u; candidates=%llu; picked=%u.",
                static_cast<unsigned long long>(scan), count, goldSeen, withinRange, blocked,
                static_cast<unsigned long long>(candidateCount), pickedCount);
            Context->LogInfo(message);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (ShouldLogDiagnostic()) Context->LogWarn("GoldPickit: gold scan skipped after a native exception.");
    }
}

auto FindPlayer(void* game, std::uint32_t id) noexcept -> void* {
    __try {
        if (!game || !GetServerUnit || id == UINT32_MAX) return nullptr;
        void* player = GetServerUnit(game, 0, id);
        return player && UnitType(player) == 0 && UnitId(player) == id ? player : nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
auto IsWalkingPlayer(void* player) noexcept -> bool {
    __try {
        const auto mode = UnitMode(player);
        return mode == 2 || mode == 3 || mode == 6;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
auto CaptureActor(void* game, void* player, std::uint32_t& id) noexcept -> bool {
    __try {
        if (!game || !player || !GetServerUnit || UnitType(player) != 0) return false;
        id = UnitId(player);
        return id != UINT32_MAX && GetServerUnit(game, 0, id) == player;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
auto ValidatePickupEntry() noexcept -> bool {
    const D2RL::DiagnosticsServiceV1* diagnostics{};
    if (Context->QueryService(D2RL::ServiceId::Diagnostics, D2RL::DiagnosticsServiceV1Version, &diagnostics) == D2RL::ServiceQueryResult::Success
        && D2RL::HasDiagnosticsServiceV1Field(diagnostics, D2RL::DiagnosticsServiceV1RequiredSize)
        && diagnostics->queryHookStatus) {
        const D2RL::Diagnostics::HookQuery query{D2RL::Diagnostics::HookQuerySize, 0, PickupRva, PickupExpected.data(), static_cast<std::uint32_t>(PickupExpected.size()), 0};
        D2RL::Diagnostics::HookStatus status{}; status.structSize = D2RL::Diagnostics::HookStatusSize;
        if (diagnostics->queryHookStatus(Context, &query, &status) == D2RL::Diagnostics::Result::Success) {
            const auto unchanged = status.state == D2RL::Diagnostics::ModificationState::Unchanged;
            const auto known = status.state == D2RL::Diagnostics::ModificationState::Tracked && status.kind == D2RL::Diagnostics::ModificationKind::InlineHook;
            status.ownerPluginId[sizeof(status.ownerPluginId)-1] = '\0';
            if (RuffnecKk::AutoPickup::AcceptPickupEntry(unchanged, known, status.ownerCount, status.ownerPluginId)) {
                if (!unchanged) Context->LogInfo("GoldPickit: using Auto Deposit's tracked pickup entry; its normal deposit processing remains in the call path.");
                return true;
            }
            Context->LogError("GoldPickit: unexpected modification of the pickup entry; nothing was patched.");
            return false;
        }
    }
    return Context->CheckExpectedBytes(PickupRva, PickupExpected.data(), static_cast<std::uint32_t>(PickupExpected.size()));
}
auto ValidateRuntime() noexcept -> bool {
    bool valid = true;
    valid = Context->CheckExpectedBytes(GetUnitRoomRva, GetUnitRoomExpected.data(), static_cast<std::uint32_t>(GetUnitRoomExpected.size())) && valid;
    valid = Context->CheckExpectedBytes(GetServerUnitRva, GetServerUnitExpected.data(), static_cast<std::uint32_t>(GetServerUnitExpected.size())) && valid;
    valid = Context->CheckExpectedBytes(GetRoomNeighboursRva, GetRoomNeighboursExpected.data(), static_cast<std::uint32_t>(GetRoomNeighboursExpected.size())) && valid;
    valid = Context->CheckExpectedBytes(GetRoomFirstUnitRva, GetRoomFirstUnitExpected.data(), static_cast<std::uint32_t>(GetRoomFirstUnitExpected.size())) && valid;
    valid = Context->CheckExpectedBytes(GetNextUnitRva, GetNextUnitExpected.data(), static_cast<std::uint32_t>(GetNextUnitExpected.size())) && valid;
    valid = Context->CheckExpectedBytes(UnitTypeRva, UnitTypeExpected.data(), static_cast<std::uint32_t>(UnitTypeExpected.size())) && valid;
    valid = Context->CheckExpectedBytes(UnitIdRva, UnitIdExpected.data(), static_cast<std::uint32_t>(UnitIdExpected.size())) && valid;
    valid = Context->CheckExpectedBytes(UnitModeRva, UnitModeExpected.data(), static_cast<std::uint32_t>(UnitModeExpected.size())) && valid;
    valid = Context->CheckExpectedBytes(UnitDistanceRva, UnitDistanceExpected.data(), static_cast<std::uint32_t>(UnitDistanceExpected.size())) && valid;
    valid = Context->CheckExpectedBytes(UnitCollisionRva, UnitCollisionExpected.data(), static_cast<std::uint32_t>(UnitCollisionExpected.size())) && valid;
    valid = Context->CheckExpectedBytes(GetItemCodeRva, GetItemCodeExpected.data(), static_cast<std::uint32_t>(GetItemCodeExpected.size())) && valid;
    return ValidatePickupEntry() && valid;
}
void ResolveRuntime() noexcept {
    GetUnitRoom = At<GetUnitRoomFn>(GetUnitRoomRva); GetServerUnit = At<GetServerUnitFn>(GetServerUnitRva);
    GetRoomNeighbours = At<GetRoomNeighboursFn>(GetRoomNeighboursRva);
    GetRoomFirstUnit = At<UnitFn>(GetRoomFirstUnitRva); GetNextUnit = At<UnitFn>(GetNextUnitRva);
    UnitType = At<UnitIntFn>(UnitTypeRva); UnitId = At<UnitIntFn>(UnitIdRva); UnitMode = At<UnitIntFn>(UnitModeRva);
    UnitDistance = At<UnitPairFn>(UnitDistanceRva); UnitCollision = At<CollisionFn>(UnitCollisionRva);
    Pickup = At<PickupFn>(PickupRva); GetItemCode = At<GetItemCodeFn>(GetItemCodeRva);
}
void ResetRuntime() noexcept {
    ResetCooldowns();
    GetUnitRoom = nullptr; GetServerUnit = nullptr; GetRoomNeighbours = nullptr; GetRoomFirstUnit = nullptr; GetNextUnit = nullptr;
    UnitType = nullptr; UnitId = nullptr; UnitMode = nullptr; UnitDistance = nullptr;
    UnitCollision = nullptr; Pickup = nullptr; GetItemCode = nullptr;
    for (auto* n : {&Metrics.goldScans, &Metrics.goldAttempts, &Metrics.goldPicked, &Metrics.goldCooldownSkips}) n->store(0);
    DiagnosticMessages.store(0);
}
}
auto Start(const D2RL::PluginContext* context) noexcept -> bool {
    std::lock_guard lock(RuntimeMutex);
    Context = context; Base = reinterpret_cast<std::uint8_t*>(context->exeBase); ResetRuntime();
    if (!Base || !ValidateRuntime()) { ResetRuntime(); return false; }
    ResolveRuntime();
    return true;
}
void Stop() noexcept {
    std::lock_guard lock(RuntimeMutex);
    ResetRuntime(); Base = nullptr; Context = nullptr;
}
void ResetSession() noexcept {
    std::lock_guard lock(RuntimeMutex);
    ResetCooldowns();
}
auto CaptureWalkingPlayer(void* game, void* player, std::uint32_t& playerId) noexcept -> bool {
    std::lock_guard lock(RuntimeMutex);
    return CaptureActor(game, player, playerId);
}
// Returns true while the player still walks or runs.
auto WalkingGoldScan(void* game, std::uint32_t playerId, std::uint32_t range) noexcept -> bool {
    std::lock_guard lock(RuntimeMutex);
    auto* player = FindPlayer(game, playerId);
    if (!player) return false;
    if (!IsWalkingPlayer(player)) return false;
    ScanGold(player, range, GetTickCount64());
    return true;
}
}
