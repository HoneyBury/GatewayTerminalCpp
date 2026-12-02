// 核对压力程序只统计就绪阶段之后的有效业务，固定错误处理和最终指标口径。
#include "../../../examples/v2_gateway_pressure/pressure_client_completion_policy.h"
#include "../../../examples/v2_gateway_pressure/pressure_load_metrics.h"
#include "../../../examples/v2_gateway_pressure/pressure_load_model.h"
#include "../../../examples/v2_gateway_pressure/pressure_message_counts.h"
#include "../../../examples/v2_gateway_pressure/pressure_run_termination_policy.h"
#include "../../../examples/v2_gateway_pressure/pressure_stall_watchdog_policy.h"

#include <gtest/gtest.h>

#include <chrono>

namespace {

TEST(GatewayPressureEvidenceTest, MeasurementStartsOnlyAfterEveryClientAuthenticates) {
    using Evidence = v2::gateway_pressure::LoadEvidence;
    const auto started = Evidence::Clock::time_point{};
    Evidence evidence(2, started);

    evidence.on_started();
    evidence.on_tcp_connected();
    EXPECT_FALSE(evidence.on_authenticated(started + std::chrono::seconds(1)));
    evidence.on_started();
    evidence.on_tcp_connected();
    EXPECT_TRUE(evidence.on_authenticated(started + std::chrono::seconds(2)));

    evidence.finish_measurement(started + std::chrono::seconds(7));
    const auto snapshot = evidence.snapshot(started + std::chrono::seconds(9));
    EXPECT_EQ(snapshot.target_clients, 2U);
    EXPECT_EQ(snapshot.started_clients, 2U);
    EXPECT_EQ(snapshot.tcp_connected_clients, 2U);
    EXPECT_EQ(snapshot.authenticated_clients, 2U);
    EXPECT_EQ(snapshot.peak_active_clients, 2U);
    EXPECT_TRUE(snapshot.ramp_completed);
    EXPECT_DOUBLE_EQ(snapshot.ramp_up_seconds, 2.0);
    EXPECT_DOUBLE_EQ(snapshot.steady_state_elapsed_seconds, 5.0);
}

TEST(GatewayPressureEvidenceTest, CancellationDoesNotMasqueradeAsConnection) {
    using Evidence = v2::gateway_pressure::LoadEvidence;
    Evidence evidence(2, Evidence::Clock::time_point{});

    evidence.on_started();
    evidence.on_terminal(false, true, true);
    const auto snapshot =
        evidence.snapshot(Evidence::Clock::time_point{} + std::chrono::seconds(1));

    EXPECT_EQ(snapshot.started_clients, 1U);
    EXPECT_EQ(snapshot.tcp_connected_clients, 0U);
    EXPECT_EQ(snapshot.authenticated_clients, 0U);
    EXPECT_EQ(snapshot.cancelled_clients, 1U);
    EXPECT_EQ(snapshot.cancelled_before_connect, 1U);
    EXPECT_FALSE(snapshot.measurement_started);
}

TEST(GatewayPressureEvidenceTest, FinalMessageCountsUseOnePostIoSnapshot) {
    const auto echo = v2::gateway_pressure::final_message_counts(1234, 0);
    EXPECT_EQ(echo.response_messages, 1234U);
    EXPECT_EQ(echo.push_messages, 0U);
    EXPECT_EQ(echo.total_messages, echo.response_messages);

    const auto battle = v2::gateway_pressure::final_message_counts(100, 250);
    EXPECT_EQ(battle.response_messages, 100U);
    EXPECT_EQ(battle.push_messages, 250U);
    EXPECT_EQ(battle.total_messages, battle.response_messages + battle.push_messages);
}

TEST(GatewayPressureEvidenceTest, StallWatchdogDefersToRampAndDurationLifecycles) {
    using Action = v2::gateway_pressure::StallWatchdogAction;
    using State = v2::gateway_pressure::StallWatchdogState;

    EXPECT_EQ(v2::gateway_pressure::stall_watchdog_action(State{}), Action::kRearm);
    EXPECT_EQ(v2::gateway_pressure::stall_watchdog_action({
                  .measurement_started = true,
                  .duration_timer_expected = true,
              }),
              Action::kRearm);
    EXPECT_EQ(v2::gateway_pressure::stall_watchdog_action({
                  .measurement_started = true,
                  .duration_timer_expected = true,
                  .duration_deadline_armed = true,
                  .duration_deadline_elapsed = true,
              }),
              Action::kStopMonitoring);
    EXPECT_EQ(v2::gateway_pressure::stall_watchdog_action({
                  .measurement_started = true,
                  .duration_timer_expected = true,
                  .duration_deadline_armed = true,
              }),
              Action::kStopForStall);
    EXPECT_EQ(v2::gateway_pressure::stall_watchdog_action({
                  .measurement_started = true,
                  .progress_changed = true,
              }),
              Action::kRearm);
    EXPECT_EQ(v2::gateway_pressure::stall_watchdog_action({
                  .measurement_started = true,
              }),
              Action::kStopForStall);
    EXPECT_EQ(v2::gateway_pressure::stall_watchdog_action({
                  .lifecycle_finished = true,
              }),
              Action::kStopMonitoring);
}

TEST(GatewayPressureEvidenceTest, OnlyMissingBattleErrorsDuringShutdownAreTeardown) {
    using v2::gateway_pressure::is_expected_shutdown_error;

    EXPECT_TRUE(is_expected_shutdown_error(true, true, "battle_not_found"));
    EXPECT_TRUE(is_expected_shutdown_error(true, true, "battle_not_started"));
    EXPECT_FALSE(is_expected_shutdown_error(true, false, "battle_not_found"));
    EXPECT_FALSE(is_expected_shutdown_error(false, true, "battle_not_found"));
    EXPECT_FALSE(is_expected_shutdown_error(true, true, "battle_finish_failed"));
}

TEST(GatewayPressureEvidenceTest, OverloadRequiresExpectedErrorCodeAndReason) {
    using net::protocol::ErrorCode;
    const auto check = [](ErrorCode code, std::string_view body) {
        return v2::gateway_pressure::is_expected_overload_response(static_cast<std::int32_t>(code),
                                                                   body);
    };
    EXPECT_TRUE(check(ErrorCode::kRateLimited, "gateway_queue_overloaded"));
    EXPECT_TRUE(check(ErrorCode::kRateLimited, "rate_limited,retry_after_ms=50"));
    EXPECT_TRUE(check(ErrorCode::kBattleRouteOverloaded, "battle_route_overloaded"));
    EXPECT_TRUE(check(ErrorCode::kBattleBackendUnavailable, "leaderboard_settlement_backlog_full"));
    EXPECT_FALSE(check(ErrorCode::kBattleBackendUnavailable, "battle_route_overloaded"));
    EXPECT_FALSE(check(ErrorCode::kBattleBackendUnavailable, "battle_backend_not_connected"));
}

TEST(GatewayPressureEvidenceTest, RunOutcomeDistinguishesOverloadFailureAndTimeout) {
    using v2::gateway_pressure::pressure_run_outcome;

    EXPECT_EQ(pressure_run_outcome("clients_completed", true, false, false).name, "completed");
    const auto overload = pressure_run_outcome("steady_duration_elapsed", true, false, true);
    EXPECT_EQ(overload.name, "completed_with_overload");
    EXPECT_EQ(overload.exit_code, 0);
    const auto failure = pressure_run_outcome("steady_duration_elapsed", true, true, true);
    EXPECT_EQ(failure.name, "failed");
    EXPECT_EQ(failure.exit_code, 1);
    const auto incomplete = pressure_run_outcome("steady_duration_elapsed", false, false, true);
    EXPECT_EQ(incomplete.name, "incomplete");
    EXPECT_EQ(incomplete.exit_code, 1);
    for (const auto reason :
         {"stall_watchdog", "ramp_timeout", "hard_timeout", "shutdown_timeout"}) {
        const auto timeout = pressure_run_outcome(reason, false, true, true);
        EXPECT_EQ(timeout.name, "timeout");
        EXPECT_EQ(timeout.exit_code, 3);
    }
}

TEST(GatewayPressureEvidenceTest, MultiRoomCompletionWaitsForEveryClient) {
    EXPECT_FALSE(v2::gateway_pressure::should_mark_global_completion(true, 2, 100));
    EXPECT_FALSE(v2::gateway_pressure::should_mark_global_completion(true, 99, 100));
    EXPECT_TRUE(v2::gateway_pressure::should_mark_global_completion(true, 100, 100));
    EXPECT_FALSE(v2::gateway_pressure::should_mark_global_completion(false, 100, 100));
}

TEST(GatewayPressureEvidenceTest, OpenLoopModelUsesAbsoluteFixedIntervalDeadlines) {
    using Clock = std::chrono::steady_clock;
    using v2::gateway_pressure::LoadModel;

    EXPECT_EQ(v2::gateway_pressure::parse_load_model("closed-loop"), LoadModel::kClosedLoop);
    EXPECT_EQ(v2::gateway_pressure::parse_load_model("open-loop"), LoadModel::kOpenLoop);
    EXPECT_FALSE(v2::gateway_pressure::parse_load_model("unknown").has_value());
    EXPECT_EQ(v2::gateway_pressure::load_model_name(LoadModel::kOpenLoop),
              "open_loop_fixed_interval_per_client");

    const auto start = Clock::time_point{};
    const auto first =
        v2::gateway_pressure::next_open_loop_deadline<Clock>(start, std::chrono::milliseconds(20));
    const auto second =
        v2::gateway_pressure::next_open_loop_deadline<Clock>(first, std::chrono::milliseconds(20));
    EXPECT_EQ(second - start, std::chrono::milliseconds(40));
}

} // namespace
