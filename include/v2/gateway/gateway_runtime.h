// 业务状态由网关运行时管理，线程间任务通过队列交接，诊断接口提供统计快照。
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <boost/asio/thread_pool.hpp>
#include <nlohmann/json.hpp>

#include "v2/auth/authorizer.h"
#include "v2/battle/battle_actor.h"
#include "v2/gateway/backend_metrics.h"
#include "v2/gateway/gateway_actor.h"
#include "v2/gateway/gateway_command_dispatch_helpers.h"
#include "v2/gateway/gateway_service_bridge.h"
#include "v2/gateway/leaderboard_settlement_store.h"
#include "v2/gateway/schema_validator.h"
#include "v2/match/match_protocol.h"
#include "v2/match/matchmaking_service.h"
#include "v2/player/player_actor.h"
#include "v2/room/room_actor.h"
#include "v2/runtime/actor_system.h"
#include "v2/service/service_registry.h"

namespace v2::diagnostics {
class DiagnosticsManager;
class HealthCheck;
} // namespace v2::diagnostics

namespace v2::gateway {

class BattleArchiveSink;
class RateLimiter;

class Runtime final : public GatewayCommandSink,
                      public v2::battle::BattleEventSink,
                      public v2::player::PlayerEventSink,
                      public v2::room::RoomEventSink {
  public:
    struct BattleRouteDiagnostics {
        std::uint64_t completed_tasks = 0;
        std::uint64_t queued_tasks = 0;
        std::uint64_t rejected_tasks = 0;
        std::uint64_t dropped_completions = 0;
        std::uint64_t queue_capacity = 0;
        std::uint64_t total_queue_wait_us = 0;
        std::uint64_t max_queue_wait_us = 0;
        std::uint64_t total_task_execution_us = 0;
        std::uint64_t max_task_execution_us = 0;
        std::uint64_t total_backend_route_us = 0;
        std::uint64_t max_backend_route_us = 0;
        std::uint64_t total_response_dispatch_us = 0;
        std::uint64_t max_response_dispatch_us = 0;
    };

    struct BattleArchive {
        std::string battle_id;
        std::string room_id;
        std::string reason;
        std::string triggering_user_id;
        std::uint32_t total_frames = 0;
        std::vector<std::string> participant_user_ids;
        std::string replay_payload;
        v2::battle::BattleResultSummary result;
    };

    Runtime(v2::runtime::ActorSystem& actor_system, SessionWriteSink& write_sink,
            BattleArchiveSink* archive_sink = nullptr);
    ~Runtime();

    [[nodiscard]] v2::actor::ActorRef create_gateway_actor();
    [[nodiscard]] bool is_authenticated(const GatewayCommand& command) const;
    void on_session_closed(SessionId session_id);
    void prune_rate_limit_buckets();

    bool handle(const GatewayCommand& command) override;
    void push(v2::battle::BattleEvent event) override;
    void push(v2::player::PlayerEvent event) override;
    void push(v2::room::RoomEvent event) override;

    [[nodiscard]] std::optional<BattleArchive> archived_battle(std::string_view battle_id) const;
    void set_archive_sink(BattleArchiveSink* sink) noexcept {
        archive_sink_ = sink;
    }
    void set_service_bridge(std::unique_ptr<GatewayServiceBridge> bridge);
    [[nodiscard]] GatewayServiceBridge* service_bridge() const noexcept {
        return bridge_.get();
    }

    // ── 诊断集成 ─────────────────────────────────────────
    [[nodiscard]] v2::diagnostics::DiagnosticsManager& diagnostics() noexcept {
        return *diagnostics_;
    }
    [[nodiscard]] const v2::diagnostics::DiagnosticsManager& diagnostics() const noexcept {
        return *diagnostics_;
    }
    [[nodiscard]] v2::diagnostics::HealthCheck& health_check() noexcept {
        return *health_check_;
    }
    [[nodiscard]] const v2::diagnostics::HealthCheck& health_check() const noexcept {
        return *health_check_;
    }

    // 电线诊断数据来源.这些数据向内部 DiagnosticsManager委托。
    void set_backend_metrics_for_diagnostics(std::shared_ptr<BackendMetrics> m);
    void set_service_registry_for_diagnostics(std::shared_ptr<v2::service::ServiceRegistry> r);
    [[nodiscard]] BattleRouteDiagnostics battle_route_diagnostics() const noexcept;
    struct RetainedStateMetrics {
        std::size_t connection_buckets = 0;
        std::size_t user_buckets = 0;
        std::size_t battle_completion_records = 0;
        std::size_t settlement_keys = 0;
    };
    [[nodiscard]] RetainedStateMetrics retained_state_metrics() const;
    using BattleRouteCompletionDispatcher = std::function<bool(std::function<void()>)>;
    void set_battle_route_completion_dispatcher(BattleRouteCompletionDispatcher dispatcher);
    void shutdown_battle_route_workers();
    [[nodiscard]] std::optional<std::chrono::steady_clock::time_point>
    next_leaderboard_retry() const;
    struct SettlementMetrics {
        std::uint64_t pending_batches = 0;
        std::uint64_t oldest_age_ms = 0;
        std::uint64_t delivery_failures = 0;
        std::uint64_t rejected_scores = 0;
        std::uint64_t pending_bytes = 0;
        std::uint64_t backlog_refusals = 0;
    };
    [[nodiscard]] SettlementMetrics leaderboard_settlement_metrics() const;
    void retry_leaderboard_settlement();
    void stop_leaderboard_settlement_worker();
    void open_leaderboard_settlements(const std::filesystem::path& directory,
                                      LeaderboardSettlementLimits limits = {});

    // ── 授权者集成 ─────────────────────────────────────────
    // 在成功验证后，存储角色为一个会话。
    void set_session_role(SessionId session_id, v2::auth::Role role);
    // 检查给定的消息是否被授权访问. 如果没有任何角色存储用于该会议，
    // 则会跳过检查 (默认允许).
    [[nodiscard]] bool is_session_allowed(SessionId session_id,
                                          std::uint16_t protocol_message_id) const;

    // ── 匹配的处理 ──────────────────────────────────────────
    // 当找到匹配时调用 (通过
    // MatchFoundCallback在过程中或通过 match_found从匹配后端推送).
    // 自动创建一个房间，加入匹配的玩家，
    // 准备他们，开始战斗。 match_id .
    void on_match_found(const v2::match::MatchResult& result);

  private:
    struct PendingSettlementAck {
        int expected_acks = 0;
        int received_acks = 0;
    };

    // 追踪一个在比赛队列中等候的玩家。
    struct MatchWaitEntry {
        std::string user_id;
        std::string mode;
        std::int64_t mmr;
        SessionId session_id;
        std::uint32_t request_id;
    };

    // ── 无力追踪 ─────────────────────────────────────────
    // match_ids已为空间创建处理的轨道。
    // 确保重复 MatchFound回调不会产生重复房间。
    std::unordered_set<std::string> processed_match_ids_;

    [[nodiscard]] v2::actor::ActorRef get_or_create_player(const std::string& user_id);
    [[nodiscard]] std::string session_user_id(SessionId session_id) const;
    [[nodiscard]] std::string session_room_id(SessionId session_id) const;
    [[nodiscard]] std::string battle_id_for_room(const std::string& room_id) const;
    [[nodiscard]] const std::unordered_map<SessionId, std::string>& session_users() const;
    [[nodiscard]] std::optional<SessionId> session_id_for_user(const std::string& user_id) const;
    void mark_session_authenticated(SessionId session_id, const std::string& user_id,
                                    v2::auth::Role role);
    void mark_session_room(SessionId session_id, const std::string& room_id);
    void clear_session_room(SessionId session_id);
    void mark_room_battle(const std::string& room_id, const std::string& battle_id);
    void archive_battle(const v2::battle::BattleSettlementPreparedMsg& settlement);
    static std::string
    backend_error_reason(const GatewayServiceBridge::BackendRoutingResult& result,
                         std::string fallback);
    void submit_battle_finished_push_to_leaderboard(const nlohmann::json& push,
                                                    const std::string& room_id);
    bool persist_bridge_battle_finished_push(nlohmann::json& push, const std::string& room_id,
                                             const std::string& fallback_battle_id);
    void process_bridge_battle_finished_push(const nlohmann::json& push, const std::string& room_id,
                                             const std::string& expected_battle_id);
    void complete_bridge_battle_input(SessionId session_id, std::uint32_t request_id,
                                      const std::string& room_id, const std::string& battle_id,
                                      GatewayServiceBridge::BackendRoutingResult result);
    void
    submit_battle_settlement_to_leaderboard(const std::string& battle_id,
                                            const std::string& room_id, const std::string& reason,
                                            const std::vector<v2::battle::BattleScore>& scores);
    void process_battle_finished(const v2::battle::BattleFinishedMsg& finished);
    void process_deferred_finished(const std::string& battle_id);

    // ── 自动匹配的流量辅助器 ─────────────────────────────────
    // 发送kMatchFoundPush给所有匹配的玩家。
    void send_match_found_pushes(const v2::match::MatchResult& result, const std::string& room_id);

    // 从一个 MatchResult创建了一个房间，并加入所有玩家。
    // 在成功时返回room_id,在失败时返回空串。
    std::string create_room_from_match(const v2::match::MatchResult& result);

    // 让所有匹配的玩家都准备好。
    void ready_all_players(const v2::match::MatchResult& result, const std::string& room_id);

    // 开始争取给定的房间 (通过桥梁或本地).
    void start_battle_for_room(const std::string& room_id, const std::string& user_id);

    void emit(std::uint16_t message_id, SessionId session_id, std::uint32_t request_id,
              std::int32_t error_code, std::string body);
    void broadcast_to_room(const std::string& room_id, std::uint16_t message_id, std::string body);
    [[nodiscard]] bool should_emit_battle_frame_push(const std::string& room_id,
                                                     std::uint64_t frame_number);
    [[nodiscard]] bool battle_route_offload_enabled();
    [[nodiscard]] bool enqueue_battle_route_task(std::function<void()> task);
    void start_battle_route_workers();
    void stop_battle_route_workers();

    v2::runtime::ActorSystem& actor_system_;
    SessionWriteSink& write_sink_;
    SessionLookup lookup_;
    std::unique_ptr<RateLimiter> rate_limiter_;
    std::unordered_map<std::string, v2::actor::ActorRef> battles_by_room_id_;
    std::unordered_map<std::string, std::string> room_to_battle_id_;
    std::unordered_map<SessionId, PendingResponse> pending_login_;
    std::unordered_map<std::string, PendingResponse> pending_room_create_;
    std::unordered_map<std::string, PendingResponse> pending_room_join_;
    std::unordered_map<std::string, PendingResponse> pending_room_ready_;
    std::unordered_map<std::string, PendingResponse> pending_battle_start_;
    std::unordered_map<SessionId, PendingResponse> pending_battle_input_;
    std::unordered_map<SessionId, PendingResponse> pending_battle_end_;
    std::unordered_map<std::string, BattleArchive> archived_battles_;
    std::unordered_map<std::string, PendingSettlementAck> pending_settlement_acks_;
    std::unordered_map<std::string, v2::battle::BattleFinishedMsg> deferred_finished_events_;
    std::unordered_map<std::string, v2::runtime::ScheduleHandle> pending_battle_timeout_;
    std::string settlement_namespace_;
    std::unordered_set<std::string> pending_leaderboard_settlement_keys_;
    std::unique_ptr<LeaderboardSettlementStore> leaderboard_settlement_store_;
    std::deque<LeaderboardSettlementBatch> pending_leaderboard_settlements_;
    void update_leaderboard_settlement_backlog();
    struct SettlementDelivery {
        std::size_t next_score;
        std::uint64_t failures = 0;
        std::uint64_t rejections = 0;
    };
    SettlementDelivery deliver_leaderboard_batch(const LeaderboardSettlementBatch& batch,
                                                 std::size_t next_score);
    std::stop_source settlement_stop_;
    std::unique_ptr<boost::asio::thread_pool> settlement_worker_;
    std::future<SettlementDelivery> settlement_delivery_;
    mutable std::mutex settlement_metrics_mutex_;
    SettlementMetrics settlement_metrics_;
    std::uint64_t oldest_settlement_enqueued_at_ms_ = 0;
    std::size_t next_settlement_score_ = 0;
    std::chrono::steady_clock::time_point leaderboard_retry_at_;
    std::uint64_t next_battle_id_ = 1;
    std::uint32_t battle_frame_push_every_ = 0;
    std::uint32_t battle_route_worker_count_ = 0;
    std::uint32_t battle_route_queue_capacity_ = 0;
    std::unordered_map<std::string, std::uint64_t> last_emitted_battle_frame_;
    std::mutex battle_frame_push_mutex_;
    std::mutex battle_route_mutex_;
    std::condition_variable battle_route_cv_;
    std::deque<std::function<void()>> battle_route_tasks_;
    std::vector<std::thread> battle_route_workers_;
    BattleRouteCompletionDispatcher battle_route_completion_dispatcher_;
    std::atomic<bool> battle_route_stopping_{false};
    std::atomic<std::uint64_t> battle_route_completed_tasks_{0};
    std::atomic<std::uint64_t> battle_route_queued_tasks_{0};
    std::atomic<std::uint64_t> battle_route_rejected_tasks_{0};
    std::atomic<std::uint64_t> battle_route_dropped_completions_{0};
    std::atomic<std::uint64_t> battle_route_total_queue_wait_us_{0};
    std::atomic<std::uint64_t> battle_route_max_queue_wait_us_{0};
    std::atomic<std::uint64_t> battle_route_total_task_execution_us_{0};
    std::atomic<std::uint64_t> battle_route_max_task_execution_us_{0};
    std::atomic<std::uint64_t> battle_route_total_backend_route_us_{0};
    std::atomic<std::uint64_t> battle_route_max_backend_route_us_{0};
    std::atomic<std::uint64_t> battle_route_total_response_dispatch_us_{0};
    std::atomic<std::uint64_t> battle_route_max_response_dispatch_us_{0};
    struct DisconnectedBattlePlayer {
        std::string room_id;
        std::string battle_id;
    };
    std::unordered_map<std::string, DisconnectedBattlePlayer> disconnected_battle_players_;
    std::atomic<std::size_t> battle_completion_records_{0};
    std::atomic<std::size_t> settlement_key_count_{0};
    std::unordered_map<std::string, nlohmann::json> unpersisted_battle_settlements_;
    BattleArchiveSink* archive_sink_ = nullptr;
    std::unique_ptr<GatewayServiceBridge> bridge_;
    SchemaValidator schema_validator_;

    // ── 诊断和健康检查 ─────────────────────────────────────
    std::unique_ptr<v2::diagnostics::DiagnosticsManager> diagnostics_;
    std::unique_ptr<v2::diagnostics::HealthCheck> health_check_;

    // ── 会议角色追踪 (授权者) ──────────────────────────────
    std::unordered_map<SessionId, v2::auth::Role> session_roles_;
};

} // namespace v2::gateway
