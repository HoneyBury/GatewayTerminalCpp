// 哈希环使用虚拟节点分布分片路由，成员变化时只迁移相邻分片。
#pragma once
// D3:用于碎片化数据分布的一致哈希环。
// 在后端节点中分配房间和战斗。
// 虚拟节点可确保均匀 的分布和规模最小的迁移。

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace v3::cluster {

// ── FNV -1a 哈希 (快速，良好分布) ──────────────────────────────

inline std::uint32_t fnv1a_hash(const std::string& key) {
    constexpr std::uint32_t kFnvPrime = 16777619u;
    constexpr std::uint32_t kFnvOffset = 2166136261u;
    std::uint32_t hash = kFnvOffset;
    for (char c : key) {
        hash ^= static_cast<std::uint32_t>(static_cast<unsigned char>(c));
        hash *= kFnvPrime;
    }
    return hash;
}

// ── 一致的哈希戒指 ───────────────────────────────────────────────

class ConsistentHashRing {
  public:
    struct Config {
        std::uint32_t virtual_nodes = 150; // 每个物理节点的虚拟节点
    };

    ConsistentHashRing() : config_{} {}
    explicit ConsistentHashRing(Config config) : config_(std::move(config)) {}

    /// 加入一个物理节点。
    void add_node(const std::string& node_name) {
        std::lock_guard lock(mutex_);
        for (std::uint32_t i = 0; i < config_.virtual_nodes; ++i) {
            auto vnode_key = node_name + "#" + std::to_string(i);
            auto hash = fnv1a_hash(vnode_key);
            ring_[hash] = node_name;
        }
        physical_nodes_.push_back(node_name);
    }

    /// 移除一个物理节点。
    void remove_node(const std::string& node_name) {
        std::lock_guard lock(mutex_);
        for (std::uint32_t i = 0; i < config_.virtual_nodes; ++i) {
            auto vnode_key = node_name + "#" + std::to_string(i);
            auto hash = fnv1a_hash(vnode_key);
            ring_.erase(hash);
        }
        physical_nodes_.erase(
            std::remove(physical_nodes_.begin(), physical_nodes_.end(), node_name),
            physical_nodes_.end());
    }

    /// 找哪个节点拥有钥匙。
    [[nodiscard]] std::string lookup(const std::string& key) const {
        std::lock_guard lock(mutex_);
        if (ring_.empty())
            return {};

        auto hash = fnv1a_hash(key);
        auto it = ring_.lower_bound(hash);
        if (it == ring_.end()) {
            return ring_.begin()->second; // 包围
        }
        return it->second;
    }

    /// 获取一个关键 (用于复制) 的 N 继任节点。
    [[nodiscard]] std::vector<std::string> lookup_n(const std::string& key, std::size_t n) const {
        std::lock_guard lock(mutex_);
        std::vector<std::string> result;
        if (ring_.empty() || n == 0)
            return result;

        auto hash = fnv1a_hash(key);
        auto it = ring_.lower_bound(hash);

        std::vector<std::string> seen;
        for (std::size_t i = 0; i < ring_.size() && result.size() < n; ++i) {
            if (it == ring_.end())
                it = ring_.begin();
            const auto& node = it->second;
            if (std::find(seen.begin(), seen.end(), node) == seen.end()) {
                result.push_back(node);
                seen.push_back(node);
            }
            ++it;
        }
        return result;
    }

    /// 接收所有物理节点。
    [[nodiscard]] std::vector<std::string> nodes() const {
        std::lock_guard lock(mutex_);
        return physical_nodes_;
    }

    /// 环中的虚拟节点数量。
    [[nodiscard]] std::size_t size() const {
        std::lock_guard lock(mutex_);
        return ring_.size();
    }

    /// 如果删除节点，将重新映射的关键的估计分数。
    /// 对于150 个虚拟节点，这应该是1/N 左右。
    [[nodiscard]] double remap_fraction() const {
        std::lock_guard lock(mutex_);
        auto n = physical_nodes_.size();
        if (n <= 1)
            return 1.0;
        return 1.0 / static_cast<double>(n);
    }

  private:
    Config config_;
    mutable std::mutex mutex_;
    std::map<std::uint32_t, std::string> ring_; // 哈希 → node_name
    std::vector<std::string> physical_nodes_;
};

// ── 碎片路由器 ────────────────────────────────────────────────────────

/// 使用一致的哈希方式向后端节点的路线room_id和 battle_id.
class ShardRouter {
  public:
    ShardRouter()
        : room_ring_(ConsistentHashRing::Config{.virtual_nodes = 150}),
          battle_ring_(ConsistentHashRing::Config{.virtual_nodes = 100}) {}

    /// 添加一个后端节点到两个环。
    void add_backend(const std::string& node_name) {
        room_ring_.add_node(node_name);
        battle_ring_.add_node(node_name);
    }

    void remove_backend(const std::string& node_name) {
        room_ring_.remove_node(node_name);
        battle_ring_.remove_node(node_name);
    }

    /// 引导一个房间到其拥有者后端。
    [[nodiscard]] std::string route_room(const std::string& room_id) const {
        return room_ring_.lookup(room_id);
    }

    /// 将战斗推向其拥有者后端。
    [[nodiscard]] std::string route_battle(const std::string& battle_id) const {
        return battle_ring_.lookup(battle_id);
    }

    /// 拿房间戒指来诊断。
    [[nodiscard]] const ConsistentHashRing& room_ring() const {
        return room_ring_;
    }
    [[nodiscard]] const ConsistentHashRing& battle_ring() const {
        return battle_ring_;
    }

  private:
    ConsistentHashRing room_ring_;
    ConsistentHashRing battle_ring_;
};

} // namespace v3::cluster
