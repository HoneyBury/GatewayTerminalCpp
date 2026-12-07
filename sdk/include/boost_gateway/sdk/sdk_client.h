// C++ 客户端封装连接、请求与推送，业务调用通过返回值报告结果。
#pragma once
// BoostGateway SDK:主要客户类。
// 高级 API用于连接到 BoostGateway 服务器，
// 发送请求，接收响应和处理服务器推文。

#include "boost_gateway/sdk/sdk_client_types.h"
#include "boost_gateway/sdk/sdk_error_codes.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace boost_gateway {
namespace sdk {

class SdkClient {
  public:
    SdkClient();
    ~SdkClient();

    SdkClient(const SdkClient&) = delete;
    SdkClient& operator=(const SdkClient&) = delete;

    // ── 连接 ──────────────────────────────────────────────────

    /// 连接到网关服务器。 true 在成功方面。
    bool connect(const std::string& host, std::uint16_t port,
                 std::chrono::milliseconds timeout = std::chrono::seconds(5));

    /// 断开服务器。
    void disconnect();

    /// 检查目前是否连接。
    [[nodiscard]] bool is_connected() const;

    // ── 验证 ──────────────────────────────────────────────

    /// 用 user_id 登录和代币。
    LoginResult login(const std::string& user_id, const std::string& token,
                      std::chrono::milliseconds timeout = std::chrono::seconds(5));

    RegisterResult register_account(const std::string& user_id, const std::string& credential,
                                    const std::string& display_name = "",
                                    std::chrono::milliseconds timeout = std::chrono::seconds(5));

    // ── 房间 ────────────────────────────────────────────────────────

    RoomResult create_room(const std::string& room_id,
                           std::chrono::milliseconds timeout = std::chrono::seconds(5));

    RoomResult join_room(const std::string& room_id,
                         std::chrono::milliseconds timeout = std::chrono::seconds(5));

    RoomResult leave_room(const std::string& room_id,
                          std::chrono::milliseconds timeout = std::chrono::seconds(5));

    RoomResult set_ready(bool ready, std::chrono::milliseconds timeout = std::chrono::seconds(5));

    RoomQueryResult room_list(std::size_t page = 1, std::size_t page_size = 20,
                              const std::string& status = "",
                              std::chrono::milliseconds timeout = std::chrono::seconds(5));

    RoomQueryResult room_detail(const std::string& room_id,
                                std::chrono::milliseconds timeout = std::chrono::seconds(5));

    RoomQueryResult room_kick(const std::string& target_user_id,
                              std::chrono::milliseconds timeout = std::chrono::seconds(5));

    RoomQueryResult
    room_transfer_owner(const std::string& new_owner_id,
                        std::chrono::milliseconds timeout = std::chrono::seconds(5));

    // ── 战斗 ──────────────────────────────────────────────────────

    BattleStartResult start_battle(const std::string& room_id,
                                   std::chrono::milliseconds timeout = std::chrono::seconds(5));

    BattleInputResult
    send_battle_input(const std::string& input_data,
                      std::chrono::milliseconds timeout = std::chrono::seconds(5));

    BattleStateResult battle_state(const std::string& battle_id,
                                   std::chrono::milliseconds timeout = std::chrono::seconds(5));

    ReplayLoadResult replay_load(const std::string& battle_id,
                                 std::chrono::milliseconds timeout = std::chrono::seconds(5));

    // ── 匹配 ─────────────────────────────────────────────────

    MatchResult match_join(const std::string& user_id, std::int64_t mmr = 1000,
                           const std::string& mode = "1v1",
                           std::chrono::milliseconds timeout = std::chrono::seconds(5));

    MatchResult match_leave(const std::string& user_id, const std::string& mode = "1v1",
                            std::chrono::milliseconds timeout = std::chrono::seconds(5));

    MatchResult match_status(const std::string& user_id, const std::string& mode = "1v1",
                             std::chrono::milliseconds timeout = std::chrono::seconds(5));

    // ── 排行榜 ─────────────────────────────────────────────────

    LeaderboardSubmitResult
    leaderboard_submit(const std::string& user_id, const std::string& display_name,
                       std::int64_t score,
                       std::chrono::milliseconds timeout = std::chrono::seconds(5));

    LeaderboardQueryResult
    leaderboard_top(std::size_t k = 10,
                    std::chrono::milliseconds timeout = std::chrono::seconds(5));

    LeaderboardQueryResult
    leaderboard_rank(const std::string& user_id,
                     std::chrono::milliseconds timeout = std::chrono::seconds(5));

    // ── 响应 (测试) ─────────────────────────────────────────────────

    EchoResult echo(const std::string& body,
                    std::chrono::milliseconds timeout = std::chrono::seconds(5));

    // ── 同步 API (v3.4.0) ─────────────────────────────────────────────────

    /// 同步连接，回调完成。
    void async_connect(const std::string& host, std::uint16_t port,
                       std::function<void(bool)> callback,
                       std::chrono::milliseconds timeout = std::chrono::seconds(5));

    /// 同步登录，回调结果。
    void async_login(const std::string& user_id, const std::string& token,
                     std::function<void(LoginResult)> callback,
                     std::chrono::milliseconds timeout = std::chrono::seconds(5));

    /// 同步 create_room .
    void async_create_room(const std::string& room_id, std::function<void(RoomResult)> callback,
                           std::chrono::milliseconds timeout = std::chrono::seconds(5));

    /// 同步 join_room .
    void async_join_room(const std::string& room_id, std::function<void(RoomResult)> callback,
                         std::chrono::milliseconds timeout = std::chrono::seconds(5));

    /// 没有同步的战斗输入。
    void async_send_battle_input(const std::string& input_data,
                                 std::function<void(BattleInputResult)> callback,
                                 std::chrono::milliseconds timeout = std::chrono::seconds(5));

    /// 设置 async push callback (从背景接收线程调用).
    void on_async_push(std::function<void(const std::string&)> callback);

    /// 设置 async 切断回调。
    void on_async_disconnect(std::function<void()> callback);

    // ── 返回电话 ───────────────────────────────────────────────────

    /// 设置服务器推送消息的回调 (被打开，恢复，房间状态，战斗状态).
    void on_push(PushCallback callback);

    /// 设置返回电话，以实现意想不到的断开。
    void on_disconnect(DisconnectCallback callback);

    // ── 心跳 ───────────────────────────────────────────────────

    /// 在登录后调用。
    void start_heartbeat(std::chrono::seconds interval = std::chrono::seconds(15));

    void stop_heartbeat();

  private:
    class Impl;
    std::shared_ptr<Impl> impl_;
};

} // namespace sdk
} // namespace boost_gateway
