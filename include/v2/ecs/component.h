// 组件作为实体数据保存在世界中，系统通过组件访问所需状态。
#pragma once

#include <atomic>
#include <cstdint>
#include <type_traits>

namespace v2::ecs {

// 所有组件都从此继承。
// 组件是连续存储的POD或轻微可移动值类型。
struct Component {
    virtual ~Component() = default;
};

// 每个组件类型都会获得一个独特的运行时 ID用于稀少集合搜索。
using ComponentTypeId = std::uint32_t;

[[nodiscard]] inline ComponentTypeId next_component_type_id() noexcept {
    static std::atomic<ComponentTypeId> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}

// 返回一个全球唯一的 ID 每 T,分配在第一次调用。
template <typename T> [[nodiscard]] ComponentTypeId component_type_id() noexcept {
    static_assert(std::is_base_of_v<Component, T>, "T must derive from v2::ecs::Component");
    static const ComponentTypeId id = next_component_type_id();
    return id;
}

} // namespace v2::ecs
