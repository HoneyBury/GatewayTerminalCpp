// 句柄提供会话标识与操作入口，底层连接的生命周期仍由 I/O 层持有。
#pragma once

#include <compare>
#include <cstdint>

namespace v2::gateway {

/// 轻量级的无所有手柄，代表一个门口会议。
/// 在 v2 PacketBridge 界面中取代了空白 shared_ptr < net::Session
/// >,以便 v2 代码不依赖于 v1 会话类型。
class SessionHandle {
  public:
    using IdType = std::uint64_t;

    constexpr SessionHandle() noexcept : id_(0) {}

    constexpr explicit SessionHandle(IdType id) noexcept : id_(id) {}

    [[nodiscard]] constexpr IdType id() const noexcept {
        return id_;
    }

    [[nodiscard]] constexpr explicit operator IdType() const noexcept {
        return id_;
    }

    [[nodiscard]] constexpr bool valid() const noexcept {
        return id_ != 0;
    }

    constexpr auto operator<=>(const SessionHandle&) const = default;

  private:
    IdType id_{0};
};

} // namespace v2::gateway
