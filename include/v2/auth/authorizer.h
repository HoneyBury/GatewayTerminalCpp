// 网关在消息分派时按角色判断操作权限，授权决策使用客户端协议消息号。
#pragma once
// RBAC 信息级授权器

#include <cstdint>
#include <string>
#include <unordered_set>

namespace v2::auth {

enum class Role : std::uint8_t {
    kPlayer = 0,
    kAdmin = 1,
    kObserver = 2,
};

inline auto role_from_string(const std::string& s) -> Role {
    if (s == "admin")
        return Role::kAdmin;
    if (s == "observer")
        return Role::kObserver;
    return Role::kPlayer; // 默认
}

inline auto to_string(Role role) -> const char* {
    switch (role) {
    case Role::kAdmin:
        return "admin";
    case Role::kObserver:
        return "observer";
    case Role::kPlayer:
        return "player";
    }
    return "player";
}

// ── 授权者 ───────────────────────────────────────────────────────────

class Authorizer {
  public:
    Authorizer() {
        init_defaults();
    }

    /// 检查一个角色是否允许发送特定的协议信息。
    [[nodiscard]] bool is_allowed(Role role, std::uint16_t protocol_message_id) const;

    /// 给角色一个具体的信息。
    void allow(Role role, std::uint16_t msg_id) {
        rules_[static_cast<int>(role)].insert(msg_id);
    }

    /// 撤销一个特定的信息。
    void deny(Role role, std::uint16_t msg_id) {
        rules_[static_cast<int>(role)].erase(msg_id);
    }

    [[nodiscard]] static Authorizer& instance() {
        static Authorizer auth;
        return auth;
    }

  private:
    void init_defaults();

    // 每个角色的一组：允许协议消息 IDs
    std::unordered_set<std::uint16_t> rules_[3]; // 玩家，管理员，观察者
};

// ── 默认规则 ────────────────────────────────────────────────────────
// 管理员信息 (5001-5005) 只适用于管理员。
// 所有标准游戏信息都允许玩家使用。
// 观察者只能发送心跳和回声。
inline void Authorizer::init_defaults() {
    // 玩家：所有游戏消息
    auto& p = rules_[static_cast<int>(Role::kPlayer)];
    p = {
        1,    // kHeartbeatRequest
        1001, // kEchoRequest
        2001, // kLoginRequest
        2003, // kRegisterRequest
        3001, // kRoomCreateRequest
        3003, // kRoomJoinRequest
        3005, // kRoomLeaveRequest
        3007, // kRoomReadyRequest
        3010, // kRoomListRequest
        3012, // kRoomDetailRequest
        3014, // kRoomKickRequest
        3016, // kRoomTransferOwnerRequest
        4001, // kBattleStartRequest
        4003, // kBattleInputRequest
        4007, // kBattleStateRequest
        4009, // kReplayLoadRequest
        6001, // kMatchJoinRequest
        6004, // kMatchLeaveRequest
        6006, // kMatchStatusRequest
        7001, // kLeaderboardSubmitRequest
        7003, // kLeaderboardTopRequest
        7005, // kLeaderboardRankRequest
    };

    // 管理员：所有消息 + 管理员命令
    auto& a = rules_[static_cast<int>(Role::kAdmin)];
    a = p;
    a.insert({5001, 5002, 5003, 5004}); // 管理器命令

    // 观察员：仅可阅读
    auto& o = rules_[static_cast<int>(Role::kObserver)];
    o = {1, 1001, 2001}; // 只有心跳，回声，登录
}

inline bool Authorizer::is_allowed(Role role, std::uint16_t protocol_message_id) const {
    const auto& set = rules_[static_cast<int>(role)];
    return set.count(protocol_message_id) > 0;
}

} // namespace v2::auth
