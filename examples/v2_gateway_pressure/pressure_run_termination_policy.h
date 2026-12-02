// 将对局清理时限和压测关停等待分开，使退出阶段有明确的等待范围。
#pragma once

#include "net/client_protocol_ids.h"

#include <chrono>
#include <cstdint>
#include <string_view>

namespace v2::gateway_pressure {

inline constexpr auto kBattleCleanupTimeout = std::chrono::seconds(10);
inline constexpr auto kBattleStopGrace = std::chrono::seconds(12);

constexpr bool is_expected_shutdown_error(bool battle_scenario, bool global_completion,
                                          std::string_view reason) noexcept {
    return battle_scenario && global_completion &&
           (reason == "battle_not_found" || reason == "battle_not_started");
}

// 同时核对错误码和原因，避免把同一错误码下的其他业务失败视为过载。
constexpr bool is_expected_overload_response(std::int32_t code, std::string_view reason) noexcept {
    using net::protocol::ErrorCode;
    switch (static_cast<ErrorCode>(code)) {
    case ErrorCode::kRateLimited:
        return reason == "gateway_queue_overloaded" ||
               reason.starts_with("rate_limited,retry_after_ms=");
    case ErrorCode::kBattleRouteOverloaded:
        return reason == "battle_route_overloaded";
    case ErrorCode::kBattleBackendUnavailable:
        return reason == "leaderboard_settlement_backlog_full";
    default:
        return false;
    }
}

constexpr bool is_timeout(std::string_view reason) noexcept {
    return reason == "ramp_timeout" || reason == "stall_watchdog" || reason == "hard_timeout" ||
           reason == "shutdown_timeout";
}

struct RunOutcome {
    std::string_view name;
    int exit_code;
};

constexpr RunOutcome pressure_run_outcome(std::string_view reason, bool valid_evidence, bool failed,
                                          bool overloaded) noexcept {
    if (is_timeout(reason)) {
        return {"timeout", 3};
    }
    if (failed) {
        return {"failed", 1};
    }
    if (!valid_evidence) {
        return {"incomplete", 1};
    }
    return {overloaded ? "completed_with_overload" : "completed", 0};
}

} // namespace v2::gateway_pressure
