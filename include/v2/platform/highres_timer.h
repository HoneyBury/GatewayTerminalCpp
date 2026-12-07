// 需要调整系统计时精度的平台在对象生命周期内应用配置，调用方无需分别处理清理。
#pragma once

// HighResTimer — RAII辅助器用于高分辨率计时。
//
// 在 POSIX 系统上，这是无操作的;系
// 统定时器分辨率已经足够用于实时服
// 务工作负载.该类为跨平台稳定保持API.

namespace v2::platform {

class HighResTimer {
  public:
    HighResTimer() noexcept = default;

    HighResTimer(const HighResTimer&) = delete;
    HighResTimer& operator=(const HighResTimer&) = delete;

    ~HighResTimer() noexcept = default;
};

} // namespace v2::platform
