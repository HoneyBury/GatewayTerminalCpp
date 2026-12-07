// 内部消息使用统一信封和负载变体，头部记录投递所用的 Actor 与调度信息。
// v2 Actor 间消息目录，冻结于 2026-05-09。
// =====================================================
//
// 此文件定义 v2 M1 Actor 运行时的类型化消息接口。
// Actor 之间通过 MessagePayload 通信，其类型为结构体的 std::variant。
// 字符串只在网关边界解析，进入业务层前转换为结构体。
//
// 消息流向
//
//   客户端 ──ClientEnvelope──▶ GatewayActor
//                                  │
//                    GatewayCommandSink::handle()
//                                  │
//                                  ▼
//   运行时 ──────────────────────────────────────────────────────────────
//     │                                                                 │
//     ├─▶ PlayerActor:  BindSessionMsg, LoginRequestMsg,                │
//     │                 RoomAssignedMsg, BattleAssignedMsg,              │
//     │                 BattleSettlementMsg, BattleEndedMsg,             │
//     │                 SessionClosedMsg                                │
//     │                                                                 │
//     ├─▶ RoomActor:    CreateRoomMsg, JoinRoomMsg, SetReadyMsg,        │
//     │                 StartBattleMsg, BattleStartedMsg,               │
//     │                 BattleSettlementMsg, BattleEndedMsg             │
//     │                                                                 │
//     └─▶ BattleActor:  CreateBattleMsg, SubmitBattleInputMsg,          │
//                       TickBattleMsg, EndBattleMsg,                    │
//                       PlayerDisconnectedMsg                           │
//                                                                       │
//   PlayerActor ──PlayerEvent──▶ 运行时
//     LoginAcceptedMsg, SessionKickPushMsg, SessionResumePushMsg,       │
//     BattleSettlementAppliedMsg                                        │
//                                                                       │
//   RoomActor ──RoomEvent──▶ 运行时
//     BattleStartRequestedMsg, BattleStartRejectedMsg,                  │
//     BattleSettlementAppliedMsg                                        │
//                                                                       │
//   BattleActor ──BattleEvent──▶ 运行时
//     BattleCreatedMsg, BattleInputAcceptedMsg, BattleFrameAdvancedMsg, │
//     BattleSettlementPreparedMsg, BattleFinishedMsg                    │
//
// 每种 MessagePayload 类型至少由一个 Actor 处理。
//   GatewayActor:     ClientEnvelope
//   PlayerActor:      BindSessionMsg, LoginRequestMsg, RoomAssignedMsg,
//                     BattleAssignedMsg, BattleSettlementMsg,
//                     BattleEndedMsg, SessionClosedMsg
//   RoomActor:        CreateRoomMsg, JoinRoomMsg, SetReadyMsg,
//                     StartBattleMsg, BattleStartedMsg,
//                     BattleSettlementMsg, BattleEndedMsg
//   BattleActor:      CreateBattleMsg, SubmitBattleInputMsg,
//                     TickBattleMsg, EndBattleMsg, PlayerDisconnectedMsg
//
// std::string 负载仅供启动和测试使用，生产路径使用类型化消息。

#pragma once

#include <cstdint>
#include <string>
#include <variant>

#include "v2/battle/battle_actor_messages.h"
#include "v2/gateway/gateway_actor_messages.h"
#include "v2/player/player_actor_messages.h"
#include "v2/room/room_actor_messages.h"

namespace v2::actor {

using ActorId = std::uint64_t;
using TraceId = std::uint64_t;
using RequestId = std::uint32_t;

enum class MessageKind : std::uint16_t {
    kUnknown = 0,
    kUser = 1,
};

using MessagePayload = std::variant<
    std::monostate,
    std::string, // 供启动和测试使用，参见上方消息目录。
    v2::gateway::ClientEnvelope, v2::player::LoginRequestMsg, v2::player::BindSessionMsg,
    v2::player::RoomAssignedMsg, v2::player::BattleAssignedMsg, v2::player::BattleSettlementMsg,
    v2::player::BattleEndedMsg, v2::player::SessionClosedMsg, v2::player::ReconnectTimerExpiredMsg,
    v2::player::TokenRefreshMsg, v2::room::CreateRoomMsg, v2::room::JoinRoomMsg,
    v2::room::SetReadyMsg, v2::room::StartBattleMsg, v2::room::BattleStartedMsg,
    v2::room::BattleSettlementMsg, v2::room::BattleEndedMsg, v2::room::LeaveRoomMsg,
    v2::room::KickMemberMsg, v2::room::TransferOwnerMsg, v2::battle::CreateBattleMsg,
    v2::battle::SubmitBattleInputMsg, v2::battle::TickBattleMsg, v2::battle::EndBattleMsg,
    v2::battle::PlayerDisconnectedMsg, v2::battle::PlayerReconnectedMsg,
    v2::battle::DisconnectGraceTimerExpiredMsg, v2::battle::FrameAckMsg>;

struct MessageHeader {
    MessageKind kind = MessageKind::kUnknown;
    TraceId trace_id = 0;
    RequestId request_id = 0;
    ActorId source_actor = 0;
    ActorId target_actor = 0;
    std::uint64_t created_at = 0;
};

struct Message {
    MessageHeader header;
    MessagePayload payload;
};

} // namespace v2::actor
