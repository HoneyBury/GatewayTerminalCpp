// 这里定义世界的创建、输入、推进与恢复操作，Actor 和实例插件共用同一套对局规则。
#pragma once

#include "v2/battle/battle_actor_messages.h"
#include "v2/battle/battle_ecs_components.h"
#include "v2/ecs/ecs_world.h"
#include "v2/perf/hot_path_instrumentation.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace v2::battle {

struct BattleWorldClockState {
    std::uint32_t frame_number = 0;
    std::string last_trigger;
};

struct BattleWorldParticipantState {
    std::string user_id;
    bool online = true;
    std::int64_t score = 0;
    std::uint32_t last_submitted_frame = 0;
    std::uint32_t last_acked_frame = 0;
    std::int32_t pos_x = 0;
    std::int32_t pos_y = 0;
    std::int32_t facing_dx = 1;
    std::int32_t facing_dy = 0;
    std::int32_t hp = 100;
    std::int32_t max_hp = 100;
    std::int32_t damage = 10;
};

struct BattleWorldProjectileState {
    std::string projectile_id;
    std::string owner_user_id;
    std::int32_t pos_x = 0;
    std::int32_t pos_y = 0;
    std::int32_t dir_x = 1;
    std::int32_t dir_y = 0;
    bool active = true;
};

struct BattleWorldSnapshot {
    BattleWorldClockState clock;
    std::vector<BattleWorldParticipantState> participants;
    std::vector<BattleWorldProjectileState> projectiles;
};

// ─── Authoritative Entry Points ───────────────────────────────

struct BattleWorldInputResult {
    bool accepted = false;
    std::string reject_reason;
    std::uint64_t input_seq = 0;
};

struct BattleWorldFrameResult {
    std::uint32_t frame_number = 0;
    std::string trigger;
    bool should_finish = false;
    BattleFinishReason finish_reason = BattleFinishReason::kFinished;
};

struct BattleWorldDisconnectResult {
    bool participant_existed = false;
    bool battle_should_finish = false;
};

[[nodiscard]] std::unique_ptr<v2::ecs::World>
create_battle_world(const std::string& battle_id, const std::string& room_id,
                    const std::vector<std::string>& player_ids, std::uint32_t max_frames = 0);

void battle_world_set_lifecycle(v2::ecs::World& world, BattleLifecycleState lifecycle);

[[nodiscard]] std::string battle_world_battle_id(v2::ecs::World& world);
[[nodiscard]] std::string battle_world_room_id(v2::ecs::World& world);
[[nodiscard]] BattleLifecycleState battle_world_lifecycle(v2::ecs::World& world);
[[nodiscard]] std::uint32_t battle_world_frame_number(v2::ecs::World& world);

[[nodiscard]] std::vector<BattleParticipantState> battle_world_participants(v2::ecs::World& world);

void battle_world_apply_input_score(v2::ecs::World& world, const std::string& user_id,
                                    std::int64_t score);

[[nodiscard]] bool battle_world_mark_offline(v2::ecs::World& world, const std::string& user_id);

void battle_world_set_online(v2::ecs::World& world, const std::string& user_id);

[[nodiscard]] bool battle_world_should_accept_input(v2::ecs::World& world,
                                                    const std::string& user_id,
                                                    std::uint32_t submitted_frame);

void battle_world_record_submitted_frame(v2::ecs::World& world, const std::string& user_id,
                                         std::uint32_t submitted_frame);

void battle_world_record_frame_ack(v2::ecs::World& world, const std::string& user_id,
                                   std::uint32_t frame_number);

[[nodiscard]] std::uint32_t battle_world_tick(v2::ecs::World& world,
                                              const v2::ecs::FrameContext& ctx);

[[nodiscard]] std::uint64_t battle_world_append_replay_input(v2::ecs::World& world,
                                                             std::uint32_t frame_number,
                                                             const std::string& user_id,
                                                             const std::string& input_data,
                                                             std::int64_t score);

void battle_world_apply_trigger_to_frame(v2::ecs::World& world, std::uint32_t frame_number,
                                         const std::string& trigger);

[[nodiscard]] std::vector<BattleReplayInputRecord>
battle_world_collect_replay_inputs(v2::ecs::World& world);

[[nodiscard]] std::vector<BattleReplayFrameRecord>
battle_world_collect_frame_snapshots(v2::ecs::World& world);

[[nodiscard]] std::vector<BattleScore>
battle_world_collect_scores(v2::ecs::World& world,
                            const std::vector<BattleParticipantState>& participants);

[[nodiscard]] BattleResultSummary
battle_world_build_result_summary(v2::ecs::World& world, const std::string& battle_id,
                                  const std::string& room_id,
                                  const std::vector<BattleParticipantState>& participants,
                                  BattleFinishReason reason, std::uint32_t total_frames);

[[nodiscard]] bool battle_world_should_finish_for_frame_limit(v2::ecs::World& world,
                                                              std::uint32_t frame_number);

[[nodiscard]] BattleWorldSnapshot battle_world_snapshot(v2::ecs::World& world);
[[nodiscard]] BattleRuntimeState battle_world_runtime_state(v2::ecs::World& world);

// ─── Authoritative Entry Points ───────────────────────────────

// Process an input authoritatively: validate, record, score, replay.
[[nodiscard]] BattleWorldInputResult battle_world_process_input(v2::ecs::World& world,
                                                                const std::string& user_id,
                                                                const std::string& input_data,
                                                                std::int64_t score,
                                                                std::uint32_t submitted_frame);

// Indexed hot path used by instance plugins that already own a stable
// user_id -> entity mapping. Invalid or mismatched handles fall back to the
// compatibility lookup performed by the overload above.
[[nodiscard]] BattleWorldInputResult
battle_world_process_input(v2::ecs::World& world, v2::ecs::EntityHandle player_entity,
                           const std::string& user_id, const std::string& input_data,
                           std::int64_t score, std::uint32_t submitted_frame);

// Advance one frame authoritatively: tick systems, check finish.
[[nodiscard]] BOOST_HOT_PATH BattleWorldFrameResult battle_world_advance_frame(
    v2::ecs::World& world, std::uint32_t next_frame, const std::string& trigger);

// Handle a player disconnect authoritatively.
[[nodiscard]] BattleWorldDisconnectResult
battle_world_handle_disconnect(v2::ecs::World& world, const std::string& user_id);

} // namespace v2::battle
