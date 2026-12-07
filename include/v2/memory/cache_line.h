// 将热点字段放到独立缓存行，以降低不同线程访问相邻字段造成的伪共享。
#pragma once

#include <cstddef>
#include <tuple>
#include <type_traits>
#include <utility>

namespace v2::memory {

// 在 x86-64 和 ARM64 (Apple 芯片,Graviton 等) 上标准缓存行大小
inline constexpr std::size_t kCacheLineSize = 64;

// 在一个缓存行上排列的空格结构. 放置在结构中的字段之间，
// 将下一个字段强加到单独的缓存线上，防止false共享。
struct alignas(kCacheLineSize) CacheLinePad {};

// ─── HotCold 分裂 ─────────────────────────────────────────────

// HotCold <Hot, Cold> 将热和冷的字段存储在单独的缓存行上，
// 以便频繁向一个写信不会使其它核心的缓存线无效。
template <typename Hot, typename Cold> class HotCold {
  public:
    // 从转发的参数 tuples 中构建。
    template <typename... HotArgs, typename... ColdArgs>
    HotCold(std::piecewise_construct_t, std::tuple<HotArgs...> hot_args,
            std::tuple<ColdArgs...> cold_args)
        : hot_(std::make_from_tuple<Hot>(std::move(hot_args))),
          cold_(std::make_from_tuple<Cold>(std::move(cold_args))) {}

    // 默认的构建要求两种类型都是默认可构建的。
    HotCold() requires std::is_default_constructible_v<Hot> && std::is_default_constructible_v<Cold>
        : hot_(), cold_() {}

    [[nodiscard]] Hot& hot() noexcept {
        return hot_.value;
    }
    [[nodiscard]] const Hot& hot() const noexcept {
        return hot_.value;
    }
    [[nodiscard]] Cold& cold() noexcept {
        return cold_.value;
    }
    [[nodiscard]] const Cold& cold() const noexcept {
        return cold_.value;
    }

  private:
    // 每个字段都被包裹在一个缓存行对齐的结构中.它们
    // 之间的填充保证了分离，即使 structs 在内存中相邻。
    struct alignas(kCacheLineSize) HotStorage {
        Hot value;
    };
    struct alignas(kCacheLineSize) ColdStorage {
        Cold value;
    };

    HotStorage hot_;
    CacheLinePad pad_;
    ColdStorage cold_;
};

// ─── 编译时间验证 ─────────────────────────────────

static_assert(sizeof(CacheLinePad) == kCacheLineSize,
              "CacheLinePad must be exactly one cache line");
static_assert(alignof(CacheLinePad) == kCacheLineSize,
              "CacheLinePad must align to cache line boundary");

// 检查HotCold 将字段放置在不同的缓存行上。
// 两个缓存行上排列的 structs + 一个填充板至少提供3 个缓存行。
static_assert(sizeof(HotCold<int, int>) >= kCacheLineSize * 2,
              "Hot and Cold fields must be on separate cache lines");

} // namespace v2::memory
