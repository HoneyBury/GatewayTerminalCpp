// 按动作类型校验格式和数值范围，避免业务插件接收到无效输入。
#pragma once
// 2.3.0 防欺骗：服务器授权输入验证。
// 在接受客户端输入到权威模拟之前，
// 验证战斗输入格式，值范围和业务规则。

#include <cstdint>
#include <string>
#include <string_view>

namespace v2::battle {

struct InputValidationResult {
    bool valid = false;
    std::string error; // reject_reason用于无效输入

    // 从"move:x,y"格式中提取的移动坐标
    std::int32_t target_x = 0;
    std::int32_t target_y = 0;

    // 从"attack:target"格式提取的攻击目标
    std::string attack_target;

    // 从"finish:reason"格式中提取的结尾理由
    std::string finish_reason;
};

// ── 配置 ───────────────────────────────────────────────────────

struct InputValidatorConfig {
    // 移动边界
    std::int32_t min_pos = 0;
    std::int32_t max_pos = 1000;

    // 玩家可以在单个框架中移动的最大距离 (尤克利德式)
    std::int32_t max_move_delta = 200;

    // 攻击界限
    std::int32_t max_damage = 50;
    std::int32_t min_damage = 1;

    // 降温：攻击间的最小框架
    std::uint32_t attack_cooldown_frames = 3;
};

// ── 验证器 ────────────────────────────────────────────────────────────

class InputValidator {
  public:
    explicit InputValidator(InputValidatorConfig config = {}) : config_(config) {}

    /// 验证战斗输入数据链。
    /// 支持格式：
    ///   "move:123,456" — 移动到位置 (x,y)
    ///   "attack:target" — 攻击一个玩家
    ///   "finish:surrender" / "finish:timeout"  表示结束战斗
    [[nodiscard]] InputValidationResult
    validate(std::string_view input_data, std::int32_t current_x, std::int32_t current_y) const;

    /// 检查运动是否在速度限制范围内。
    [[nodiscard]] bool is_move_within_bounds(std::int32_t from_x, std::int32_t from_y,
                                             std::int32_t to_x, std::int32_t to_y) const;

    /// 检查损坏是否在允许范围内。
    [[nodiscard]] bool is_damage_valid(std::int32_t damage) const {
        return damage >= config_.min_damage && damage <= config_.max_damage;
    }

    /// 检查自上一次袭击以来是否已经过了足够的框架。
    [[nodiscard]] bool is_attack_allowed(std::uint32_t current_frame,
                                         std::uint32_t last_attack_frame) const {
        return (current_frame - last_attack_frame) >= config_.attack_cooldown_frames;
    }

    [[nodiscard]] const InputValidatorConfig& config() const {
        return config_;
    }

  private:
    InputValidatorConfig config_;
};

// ── 实现 ───────────────────────────────────────────────────────

inline InputValidationResult InputValidator::validate(std::string_view input_data,
                                                      std::int32_t current_x,
                                                      std::int32_t current_y) const {

    InputValidationResult result;

    if (input_data.empty()) {
        result.error = "empty_input";
        return result;
    }

    // 分析 "move:x,y"
    if (input_data.starts_with("move:")) {
        auto coords = input_data.substr(5);
        auto comma = coords.find(',');
        if (comma == std::string_view::npos || comma == 0 || comma == coords.size() - 1) {
            result.error = "invalid_move_format";
            return result;
        }

        char* end = nullptr;
        auto x_str = std::string(coords.substr(0, comma));
        auto y_str = std::string(coords.substr(comma + 1));
        auto x = std::strtol(x_str.c_str(), &end, 10);
        if (end != x_str.c_str() + x_str.size()) {
            result.error = "invalid_move_coord_x";
            return result;
        }
        auto y = std::strtol(y_str.c_str(), &end, 10);
        if (end != y_str.c_str() + y_str.size()) {
            result.error = "invalid_move_coord_y";
            return result;
        }

        // 位置边界
        if (x < config_.min_pos || x > config_.max_pos || y < config_.min_pos ||
            y > config_.max_pos) {
            result.error = "move_out_of_bounds";
            return result;
        }

        // 速度检查 (远程检测)
        if (!is_move_within_bounds(current_x, current_y, static_cast<std::int32_t>(x),
                                   static_cast<std::int32_t>(y))) {
            result.error = "move_too_fast";
            return result;
        }

        result.valid = true;
        result.target_x = static_cast<std::int32_t>(x);
        result.target_y = static_cast<std::int32_t>(y);
        return result;
    }

    // 分析 "attack:target"
    if (input_data.starts_with("attack:")) {
        auto target = input_data.substr(7);
        if (target.empty()) {
            result.error = "invalid_attack_target";
            return result;
        }
        result.valid = true;
        result.attack_target = std::string(target);
        return result;
    }

    // 分析 "finish:reason"
    if (input_data.starts_with("finish:")) {
        auto reason = input_data.substr(7);
        if (reason.empty()) {
            result.error = "invalid_finish_reason";
            return result;
        }
        result.valid = true;
        result.finish_reason = std::string(reason);
        return result;
    }

    result.error = "unknown_input_type";
    return result;
}

inline bool InputValidator::is_move_within_bounds(std::int32_t from_x, std::int32_t from_y,
                                                  std::int32_t to_x, std::int32_t to_y) const {
    auto dx = to_x > from_x ? to_x - from_x : from_x - to_x;
    auto dy = to_y > from_y ? to_y - from_y : from_y - to_y;
    // 曼哈顿距离检查 (快速，保守)
    return (dx + dy) <= config_.max_move_delta;
}

} // namespace v2::battle
