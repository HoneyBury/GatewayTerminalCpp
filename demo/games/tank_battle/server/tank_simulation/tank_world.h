// 地图边界、玩家位置和动作由仿真世界维护，插件只提交输入和读取结果。
#pragma once

#include <cstdint>
#include <nlohmann/json.hpp>
#include <string>
#include <unordered_map>
#include <vector>

namespace tank {

// ─── 常数 ──────────────────────────────────────────────────────

inline constexpr int kMapWidth = 20;
inline constexpr int kMapHeight = 15;
inline constexpr int kMaxPlayers = 4;
inline constexpr int kInitialHp = 100;
inline constexpr int kBulletDamage = 25;
inline constexpr int kFireCooldownTicks = 3;
inline constexpr int kKillScore = 100;
inline constexpr int kDamageScorePerHp = 1;
inline constexpr int kSurvivalBonus = 50;
inline constexpr int kWinBonus = 200;

// ─── 方向 ──────────────────────────────────────────────────────

enum class Direction : std::uint16_t {
    kUp = 0,
    kRight = 90,
    kDown = 180,
    kLeft = 270,
};

inline bool is_valid_direction(int d) {
    return d == 0 || d == 90 || d == 180 || d == 270;
}

inline void direction_to_delta(Direction dir, int& dx, int& dy) {
    dx = 0;
    dy = 0;
    switch (dir) {
    case Direction::kUp:
        dy = -1;
        break;
    case Direction::kRight:
        dx = 1;
        break;
    case Direction::kDown:
        dy = 1;
        break;
    case Direction::kLeft:
        dx = -1;
        break;
    }
}

// ─── 位置 ───────────────────────────────────────────────────────

struct Position {
    int x = 0;
    int y = 0;

    bool operator==(const Position& o) const {
        return x == o.x && y == o.y;
    }
    bool operator!=(const Position& o) const {
        return !(*this == o);
    }
};

// ─── 行动类型 ───────────────────────────────────────────────────

enum class ActionType : std::uint8_t {
    kMove = 0,
    kFire = 1,
    kStop = 2,
};

// ─── 坦克状态 ─────────────────────────────────────────────────────

struct TankState {
    std::string user_id;
    Position pos;
    Direction direction = Direction::kUp;
    int hp = kInitialHp;
    bool alive = true;
    int fire_cooldown_remaining = 0;
    int kills = 0;
    int deaths = 0;
    int damage_dealt = 0;
    int score = 0;
};

// ─── 弹头状态 ───────────────────────────────────────────────────

struct BulletState {
    std::uint64_t id = 0;
    Position pos;
    int dx = 0;
    int dy = 0;
    std::string owner_user_id;
    bool active = true;
};

// ─── 世界事件 (即时拍照) ─────────────────────────────────────

struct WorldEvent {
    std::string type;   // "bullet_hit", "tank_destroyed", "tick"
    std::string actor;  // user_id或bullet_id
    std::string target; // user_id
    int damage = 0;
    int frame = 0;
};

// ─── 世界快照 ─────────────────────────────────────────────────

struct WorldSnapshot {
    int frame = 0;
    std::vector<TankState> tanks;
    std::vector<BulletState> bullets;
    std::vector<WorldEvent> events;
    bool finished = false;
    std::string finish_reason;
    std::string winner_user_id;

    nlohmann::json to_json() const;
};

// ─── 输入操作 (从播放器) ─────────────────────────────────────

struct InputAction {
    ActionType type;
    int dx = 0; // 移动
    int dy = 0;
    int direction = 0; // 对火灾 (0/90/180/270)
};

struct PlayerInput {
    std::string user_id;
    std::uint64_t seq = 0;
    std::vector<InputAction> actions;
};

// ─── 发育点 ────────────────────────────────────────────────────

struct SpawnPoint {
    int x;
    int y;
};

// ─── 决心主义的坦克世界 ───────────────────────────────────────
//
// 没有外部的依赖性。
// 同一个 PlayerInputs 的序列产生相同的 WorldSnapshots.

class TankWorld {
  public:
    TankWorld();

    // 用玩家和可选地图/墙壁布局来启动世界。
    void init(const std::vector<std::string>& player_ids, int max_frames = 0,
              int map_width = kMapWidth, int map_height = kMapHeight);

    // 处理一批玩家输入，然后提前一个点击。
    // 返回true如果世界还在运行，false如果完成。
    bool tick(const std::vector<PlayerInput>& inputs);

    // 处理单个玩家的输入 (称为点击).
    // 如果该行动被拒绝，返回false (反作弊).
    bool apply_action(const std::string& user_id, const InputAction& action);

    // ─── 防欺诈 ──────────────────────────────────────────────

    // 在申请之前验证移动行动
    bool validate_move(const TankState& tank, int dx, int dy) const;

    // 在应用之前验证消防行动
    bool validate_fire(const TankState& tank) const;

    // ─── 问题 ─────────────────────────────────────────────────

    [[nodiscard]] const WorldSnapshot& snapshot() const {
        return snapshot_;
    }
    [[nodiscard]] int frame() const {
        return current_frame_;
    }
    [[nodiscard]] bool is_finished() const {
        return finished_;
    }
    [[nodiscard]] const std::vector<TankState>& tanks() const {
        return tanks_;
    }
    [[nodiscard]] const std::vector<BulletState>& bullets() const {
        return bullets_;
    }

    // 在 user_id 中找到一个库 (用于反作弊/插件查询)
    TankState* find_tank(const std::string& user_id);
    [[nodiscard]] const TankState* find_tank(const std::string& user_id) const;

    // 得到一个 JSON结算负载
    [[nodiscard]] nlohmann::json build_settlement() const;

  private:
    int current_frame_ = 0;
    int max_frames_ = 0;
    int map_width_ = kMapWidth;
    int map_height_ = kMapHeight;
    bool finished_ = false;
    std::vector<TankState> tanks_;
    std::vector<BulletState> bullets_;
    std::vector<WorldEvent> pending_events_;
    WorldSnapshot snapshot_;
    std::uint64_t next_bullet_id_ = 1;
    std::vector<SpawnPoint> spawn_points_;
    std::vector<Position> walls_;

    // 内部方法
    void generate_walls();
    void assign_spawn_points(const std::vector<std::string>& player_ids);
    void move_bullets();
    void check_collisions();
    void check_finish_condition();
    bool is_wall_at(int x, int y) const;
    bool is_tank_at(int x, int y, const std::string& exclude_user = "") const;
    void build_snapshot();
    void clear_pending_events();
};

} // namespace tank
