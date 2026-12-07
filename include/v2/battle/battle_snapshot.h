// 快照记录 ECS 中可恢复的状态，恢复入口将该状态重新写入世界。
#pragma once

#include <string>
#include <string_view>

namespace v2::ecs {
class World;
} // namespace v2::ecs

namespace v2::battle {

// 连载全部 ECS 世界国家到一个 JSON 一个快照。
[[nodiscard]] std::string battle_world_snapshot_to_json(v2::ecs::World& world);

// 从以前拍摄的 JSON快照中恢复ECS世界状态。
// 世界必须已经通过create_battle_world () 启动。
// 返回 false 如果快照是错误的或不兼容的。
[[nodiscard]] bool battle_world_restore_from_json(v2::ecs::World& world, std::string_view json);

} // namespace v2::battle
