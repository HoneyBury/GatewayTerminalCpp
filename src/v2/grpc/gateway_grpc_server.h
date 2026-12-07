// 异步 RPC 处理共享完成队列，服务实现在回调中调用网关业务边界。
#pragma once

// 网关 gRPC 服务实现。
//
// 使用 RequestLogin 和 RequestLogout RPC 实现 Gateway::AsyncService。
// 业务逻辑复用 v2/gateway/gateway_command_parser.h 中
// 已有的网关命令解析与校验。
//
// 仅定义 BOOST_BUILD_GRPC 时编译。

#ifdef BOOST_BUILD_GRPC

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <grpcpp/grpcpp.h>
#include <grpcpp/server_context.h>

#include "v2/auth/authorizer.h"
#include "v2/grpc/grpc_server_base.h"

// 通过 project_proto解决的生成protobuf / gRPC标题包括路径
#include <gateway.grpc.pb.h>
#include <gateway.pb.h>

namespace v2::grpc {

class LoginCallData;
class LogoutCallData;
class HealthCallData;
class RoomCreateCallData;
class RoomJoinCallData;
class RoomLeaveCallData;
class RoomReadyCallData;
class MatchJoinCallData;
class MatchLeaveCallData;
class MatchStatusCallData;
class LeaderboardSubmitCallData;
class LeaderboardTopCallData;
class LeaderboardRankCallData;
class BattleCreateCallData;
class BattleInputCallData;
class BattleStateCallData;
class BattleStateStreamCallData;
class BattleFinishCallData;

// -------------------------------------------------------------------
// GatewayGrpcServer 实现网关 gRPC 服务。
//
// 生命周期
//   1. 用端口和可选回调构造服务。
//   2. 调用 start() 开始提供服务。
//   3. 调用 shutdown() 优雅停机。
//
// 异步 gRPC 接口为每种 RPC 使用对应的 CallData 对象。
// 每个 CallData 向 AsyncService 注册，以接收下一条同类请求。
// 请求到达并处理后，CallData 创建新对象
// 来接收后续请求。
//
// 外部代码可按以下方式驱动完成队列。
//   auto* cq = server.completion_queue();
//   void* tag; bool ok;
//   while (cq->Next(&tag, &ok)) {
//       static_cast<GatewayGrpcServer::CompletionTag*>(tag)->proceed(ok);
//   }
// -------------------------------------------------------------------
class GatewayGrpcServer final : public GrpcServer {
  public:
    struct AuthenticatedPrincipal {
        std::string subject;
        v2::auth::Role role = v2::auth::Role::kPlayer;
    };

    using PrincipalResolver = std::function<std::optional<AuthenticatedPrincipal>(
        const ::grpc::ServerContext& context, std::string& out_error)>;

    struct SecurityOptions {
        GrpcTlsServerOptions tls;
        bool require_authenticated_principal;
        PrincipalResolver principal_resolver;

        SecurityOptions() : require_authenticated_principal(false) {}
    };

    struct BattleStateStreamMetricsSnapshot {
        std::uint64_t started = 0;
        std::uint64_t active = 0;
        std::uint64_t completed = 0;
        std::uint64_t cancelled = 0;
    };

    /// 总结每个完成队列标签的基础. 流式传输 RPCs
    /// 使用专用标签用于写作，定时器和客户端取消，
    /// 因此这些事件可与接收新请求的标签区分。
    class CompletionTag {
      public:
        virtual ~CompletionTag() = default;
        virtual void proceed(bool ok) = 0;
    };

    /// 对于每- RPC状态机的抽象基础。
    class CallData : public CompletionTag {
      public:
        virtual ~CallData() = default;
        /// 驱动国家机器 (称为 CQ投票循环).
        virtual void proceed(bool ok) = 0;
    };

    /// 在成功登录时调用回复. 如果登录继续，
    /// 则返回 true,拒绝false.设置后，
    /// 回复在默认验证逻辑之前运行。
    using LoginAuthCallback = std::function<bool(const std::string& user_id,
                                                 const std::string& token, std::string& out_error)>;

    /// 在登录时调用回报。
    using LogoutCallback =
        std::function<void(const std::string& user_id, const std::string& session_id)>;

    using RoomCreateCallback =
        std::function<bool(const std::string& user_id, const std::string& room_id,
                           std::int32_t& out_member_count, std::string& out_error)>;

    using RoomJoinCallback =
        std::function<bool(const std::string& user_id, const std::string& room_id,
                           std::int32_t& out_member_count, std::string& out_error)>;

    using RoomLeaveCallback = std::function<bool(
        const std::string& user_id, const std::string& room_id, bool& out_was_owner,
        std::string& out_new_owner_id, std::string& out_error)>;

    using RoomReadyCallback =
        std::function<bool(const std::string& user_id, const std::string& room_id, bool ready,
                           bool& out_all_ready, std::string& out_error)>;

    using MatchJoinCallback =
        std::function<bool(const std::string& user_id, std::int64_t mmr, const std::string& mode,
                           bool& out_queued, std::string& out_error)>;

    using MatchLeaveCallback =
        std::function<bool(const std::string& user_id, const std::string& mode, bool& out_left,
                           std::string& out_error)>;

    using MatchStatusCallback =
        std::function<bool(const std::string& user_id, const std::string& mode, bool& out_matched,
                           std::string& out_match_id, std::int64_t& out_avg_mmr,
                           std::int32_t& out_queue_size, std::string& out_error)>;

    using LeaderboardSubmitCallback =
        std::function<bool(const std::string& user_id, const std::string& display_name,
                           std::int64_t score, std::int64_t& out_rank, std::string& out_error)>;

    using LeaderboardTopCallback = std::function<bool(
        std::int32_t k, std::vector<boost::gateway::v3::LeaderboardEntry>& out_entries,
        std::string& out_error)>;

    using LeaderboardRankCallback =
        std::function<bool(const std::string& user_id, std::int64_t& out_rank,
                           std::int64_t& out_score, std::string& out_error)>;

    using BattleCreateCallback =
        std::function<bool(const std::string& battle_id, const std::string& room_id,
                           const std::vector<std::string>& player_ids, std::uint32_t max_frames,
                           std::string& out_error)>;

    using BattleInputCallback = std::function<bool(
        const std::string& user_id, const std::string& battle_id, const std::string& input_data,
        std::uint32_t submitted_frame, std::uint64_t& out_input_seq,
        std::uint32_t& out_frame_number, std::string& out_error)>;

    using BattleStateCallback = std::function<bool(
        const std::string& battle_id, std::uint32_t& out_frame_number, std::string& out_error)>;

    using BattleFinishCallback = std::function<bool(
        const std::string& user_id, const std::string& battle_id, const std::string& reason,
        std::uint32_t& out_total_frames, std::string& out_error)>;

    explicit GatewayGrpcServer(
        std::uint16_t port, LoginAuthCallback login_auth = nullptr,
        LogoutCallback logout_cb = nullptr, RoomCreateCallback room_create_cb = nullptr,
        RoomJoinCallback room_join_cb = nullptr, RoomLeaveCallback room_leave_cb = nullptr,
        RoomReadyCallback room_ready_cb = nullptr, MatchJoinCallback match_join_cb = nullptr,
        MatchLeaveCallback match_leave_cb = nullptr, MatchStatusCallback match_status_cb = nullptr,
        LeaderboardSubmitCallback leaderboard_submit_cb = nullptr,
        LeaderboardTopCallback leaderboard_top_cb = nullptr,
        LeaderboardRankCallback leaderboard_rank_cb = nullptr,
        BattleCreateCallback battle_create_cb = nullptr,
        BattleInputCallback battle_input_cb = nullptr,
        BattleStateCallback battle_state_cb = nullptr,
        BattleFinishCallback battle_finish_cb = nullptr, SecurityOptions security_options = {});

    ~GatewayGrpcServer() override;

    // 禁止复制和移动。
    GatewayGrpcServer(const GatewayGrpcServer&) = delete;
    GatewayGrpcServer& operator=(const GatewayGrpcServer&) = delete;

    /// 该服务器追踪的目前活跃 (认证)
    /// 会议数量.用于健康检查响应。
    std::uint32_t active_sessions() const noexcept {
        return active_sessions_;
    }

    /// 访问外部投票的完成队列。
    ::grpc::ServerCompletionQueue* completion_queue() noexcept {
        return cq_.get();
    }

    /// 访问异步服务 (用于种植初始CallData对象).
    boost::gateway::v3::Gateway::AsyncService& async_service() noexcept {
        return service_;
    }

    /// 为每个 RPC 类型的初始CallData实例种植完成队列.必须在启动
    /// (start) 之后和在 CQ 投票循环之前调用。
    void seed_completion_queue();

    [[nodiscard]] BattleStateStreamMetricsSnapshot battle_state_stream_metrics() const noexcept {
        return {
            .started = battle_state_streams_started_.load(std::memory_order_relaxed),
            .active = battle_state_streams_active_.load(std::memory_order_relaxed),
            .completed = battle_state_streams_completed_.load(std::memory_order_relaxed),
            .cancelled = battle_state_streams_cancelled_.load(std::memory_order_relaxed),
        };
    }

    [[nodiscard]] ::grpc::Status authorize_request(const ::grpc::ServerContext& context,
                                                   std::uint16_t protocol_message_id) const {
        if (!security_options_.require_authenticated_principal) {
            return ::grpc::Status::OK;
        }
        if (!security_options_.principal_resolver) {
            return {::grpc::StatusCode::UNAUTHENTICATED, "grpc_principal_resolver_required"};
        }
        std::string error;
        const auto principal = security_options_.principal_resolver(context, error);
        if (!principal || principal->subject.empty()) {
            return {::grpc::StatusCode::UNAUTHENTICATED,
                    error.empty() ? "grpc_authenticated_principal_required" : error};
        }
        if (!v2::auth::Authorizer::instance().is_allowed(principal->role, protocol_message_id)) {
            return {::grpc::StatusCode::PERMISSION_DENIED, "grpc_rbac_denied"};
        }
        return ::grpc::Status::OK;
    }

  private:
    friend class LoginCallData;
    friend class LogoutCallData;
    friend class HealthCallData;
    friend class RoomCreateCallData;
    friend class RoomJoinCallData;
    friend class RoomLeaveCallData;
    friend class RoomReadyCallData;
    friend class MatchJoinCallData;
    friend class MatchLeaveCallData;
    friend class MatchStatusCallData;
    friend class LeaderboardSubmitCallData;
    friend class LeaderboardTopCallData;
    friend class LeaderboardRankCallData;
    friend class BattleCreateCallData;
    friend class BattleInputCallData;
    friend class BattleStateCallData;
    friend class BattleStateStreamCallData;
    friend class BattleFinishCallData;

    void on_battle_state_stream_started() noexcept {
        battle_state_streams_started_.fetch_add(1, std::memory_order_relaxed);
        battle_state_streams_active_.fetch_add(1, std::memory_order_relaxed);
    }
    void on_battle_state_stream_finished(bool cancelled) noexcept {
        battle_state_streams_active_.fetch_sub(1, std::memory_order_relaxed);
        (cancelled ? battle_state_streams_cancelled_ : battle_state_streams_completed_)
            .fetch_add(1, std::memory_order_relaxed);
    }

    // GrpcServer接口
    void register_services(::grpc::ServerBuilder& builder) override;

    boost::gateway::v3::Gateway::AsyncService service_;
    std::unique_ptr<::grpc::ServerCompletionQueue> cq_;

    LoginAuthCallback login_auth_;
    LogoutCallback logout_cb_;
    RoomCreateCallback room_create_cb_;
    RoomJoinCallback room_join_cb_;
    RoomLeaveCallback room_leave_cb_;
    RoomReadyCallback room_ready_cb_;
    MatchJoinCallback match_join_cb_;
    MatchLeaveCallback match_leave_cb_;
    MatchStatusCallback match_status_cb_;
    LeaderboardSubmitCallback leaderboard_submit_cb_;
    LeaderboardTopCallback leaderboard_top_cb_;
    LeaderboardRankCallback leaderboard_rank_cb_;
    BattleCreateCallback battle_create_cb_;
    BattleInputCallback battle_input_cb_;
    BattleStateCallback battle_state_cb_;
    BattleFinishCallback battle_finish_cb_;
    SecurityOptions security_options_;

    std::atomic<std::uint32_t> active_sessions_{0};
    std::atomic<std::uint64_t> battle_state_streams_started_{0};
    std::atomic<std::uint64_t> battle_state_streams_active_{0};
    std::atomic<std::uint64_t> battle_state_streams_completed_{0};
    std::atomic<std::uint64_t> battle_state_streams_cancelled_{0};
};

} // namespace v2::grpc

#endif // BOOST_BUILD_GRPC 条件编译结束
