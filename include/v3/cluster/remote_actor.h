// 远程引用根据节点归属选择本地投递或序列化后转发，消息接口保持一致。
#pragma once
// D2:远程Actor运输 — 跨节点透明Actor信息。
// 扩展 v2 ActorRef 与分布式路由的节点位置意识。

#include "v2/actor/actor.h"
#include "v2/actor/actor_ref.h"
#include "v3/cluster/cluster_router.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>

namespace v3::cluster {

// 前置声明
class RemoteActorTransport;

// ── 节点意识 ActorRef ────────────────────────────────────────────────

class RemoteActorRef {
  public:
    RemoteActorRef() = default;
    RemoteActorRef(v2::actor::ActorRef local_ref, NodeId node)
        : local_ref_(local_ref), node_(std::move(node)), is_local_(true) {}

    /// 创建只远程引用 (Actor住在另一个节点上).
    static RemoteActorRef remote(v2::actor::ActorId actor_id, NodeId node) {
        RemoteActorRef ref;
        ref.remote_actor_id_ = actor_id;
        ref.node_ = std::move(node);
        ref.is_local_ = false;
        return ref;
    }

    [[nodiscard]] bool is_local() const noexcept {
        return is_local_;
    }
    [[nodiscard]] const NodeId& node() const noexcept {
        return node_;
    }
    [[nodiscard]] v2::actor::ActorId remote_id() const noexcept {
        return remote_actor_id_;
    }

    /// 发送一个信息给这个参与者 (本地或远程透明).
    void tell(v2::actor::Message msg) const;

    /// 设置用于远程传输的默认运输。
    static void set_default_transport(RemoteActorTransport* transport);

    /// 获取本地 ActorRef (只有如果is_local () 是有效的).
    [[nodiscard]] std::optional<v2::actor::ActorRef> local_ref() const {
        if (is_local_)
            return local_ref_;
        return std::nullopt;
    }

  private:
    v2::actor::ActorRef local_ref_;
    v2::actor::ActorId remote_actor_id_ = 0; // 什么时候使用? is_local
    NodeId node_;
    bool is_local_ = false;
};

// ── 演员位置注册表 ────────────────────────────────────────────

class ActorLocationRegistry {
  public:
    /// 注册一个Actor 的位置 (当Actor创建时被调用).
    void register_actor(v2::actor::ActorId actor_id, const NodeId& node) {
        std::lock_guard lock(mutex_);
        locations_[actor_id] = node;
    }

    /// 取消Actor注册 (当Actor被摧毁时调用).
    void unregister_actor(v2::actor::ActorId actor_id) {
        std::lock_guard lock(mutex_);
        locations_.erase(actor_id);
    }

    /// 查看哪个节点为Actor提供住宿。
    [[nodiscard]] std::optional<NodeId> locate(v2::actor::ActorId actor_id) const {
        std::lock_guard lock(mutex_);
        auto it = locations_.find(actor_id);
        if (it != locations_.end())
            return it->second;
        return std::nullopt;
    }

    /// 移动一个Actor到新的节点 (迁移后).
    void relocate(v2::actor::ActorId actor_id, const NodeId& new_node) {
        std::lock_guard lock(mutex_);
        locations_[actor_id] = new_node;
    }

    [[nodiscard]] std::size_t actor_count() const {
        std::lock_guard lock(mutex_);
        return locations_.size();
    }

    [[nodiscard]] std::size_t actors_on_node(const NodeId& node) const {
        std::lock_guard lock(mutex_);
        std::size_t count = 0;
        for (const auto& [id, n] : locations_) {
            if (n.node_name == node.node_name)
                ++count;
        }
        return count;
    }

  private:
    mutable std::mutex mutex_;
    std::unordered_map<v2::actor::ActorId, NodeId> locations_;
};

// ── 远程运输 ───────────────────────────────────────────────────

class RemoteActorTransport {
  public:
    using MessageSender =
        std::function<bool(const NodeId& target, const std::string& serialized_msg)>;

    explicit RemoteActorTransport(std::shared_ptr<ActorLocationRegistry> registry,
                                  std::shared_ptr<ClusterRouter> router)
        : registry_(std::move(registry)), router_(std::move(router)) {}

    /// 向一个Actor传送消息 (如果可能，在本地，如果需要，远程).
    bool route(v2::actor::ActorId target_actor_id, v2::actor::Message msg);

    /// 设置实际向远程节点发送字节的函数。
    void set_sender(MessageSender sender) {
        sender_ = std::move(sender);
    }

    /// 通过配置发送器向特定节点发送原始序列字节。
    bool send_to_node(const NodeId& target, const std::string& serialized_msg) {
        if (!sender_)
            return false;
        return sender_(target, serialized_msg);
    }

    /// 为网络运输连续化消息。
    [[nodiscard]] static std::string serialize(const v2::actor::Message& msg);

    /// 从网络运输中消散信息。
    [[nodiscard]] static std::optional<v2::actor::Message> deserialize(const std::string& data);

  private:
    std::shared_ptr<ActorLocationRegistry> registry_;
    std::shared_ptr<ClusterRouter> router_;
    MessageSender sender_;
};

// ── 实现 ──────────────────────────────────────────────────────

inline bool RemoteActorTransport::route(v2::actor::ActorId target_actor_id,
                                        v2::actor::Message msg) {
    auto location = registry_->locate(target_actor_id);
    if (!location.has_value())
        return false;

    // 检查目标是否在这个节点 (本地传输)
    // 目前，假设非本地;本地交货由 ActorSystem直接处理
    if (!sender_)
        return false;

    auto serialized = serialize(msg);
    return sender_(*location, serialized);
}

inline std::string RemoteActorTransport::serialize(const v2::actor::Message& msg) {
    // 在传输边界，信封采用与 proto/v3/common.proto 一致的字段。
    // correlation_id|source_service|target_service|timeout_ms|error_code|trace_id|span_id|payload
    // 这里独立实现编解码，无额外依赖。
    std::string result;
    auto append_u32 = [&](std::uint32_t v) {
        result.push_back(static_cast<char>(v >> 24));
        result.push_back(static_cast<char>((v >> 16) & 0xFF));
        result.push_back(static_cast<char>((v >> 8) & 0xFF));
        result.push_back(static_cast<char>(v & 0xFF));
    };
    auto append_u64 = [&](std::uint64_t v) {
        for (int i = 7; i >= 0; --i)
            result.push_back(static_cast<char>((v >> (i * 8)) & 0xFF));
    };
    auto append_string = [&](const std::string& value) {
        append_u32(static_cast<std::uint32_t>(value.size()));
        result += value;
    };

    append_u64(msg.header.request_id); // correlation_id
    append_string("actor");
    append_string("actor");
    append_u32(0); // timeout_ms
    append_u32(0); // error_code
    append_u64(msg.header.trace_id);
    append_u64(msg.header.created_at); // 暂时再使用created_at作为跨度代孕产品
    append_u32(static_cast<std::uint32_t>(msg.header.kind));
    append_u64(msg.header.source_actor);
    append_u64(msg.header.target_actor);
    append_u64(msg.header.created_at);

    std::string payload;
    if (const auto* text = std::get_if<std::string>(&msg.payload)) {
        payload = *text;
    }
    append_string(payload);

    return result;
}

inline std::optional<v2::actor::Message>
RemoteActorTransport::deserialize(const std::string& data) {
    if (data.size() < 64)
        return std::nullopt;

    auto read_u32 = [&](std::size_t& pos) -> std::uint32_t {
        if (pos + 4 > data.size())
            return 0;
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i)
            v = (v << 8) | static_cast<unsigned char>(data[pos + i]);
        pos += 4;
        return v;
    };
    auto read_u64 = [&](std::size_t& pos) -> std::uint64_t {
        if (pos + 8 > data.size())
            return 0;
        std::uint64_t v = 0;
        for (int i = 0; i < 8; ++i)
            v = (v << 8) | static_cast<unsigned char>(data[pos + i]);
        pos += 8;
        return v;
    };
    auto read_string = [&](std::size_t& pos) -> std::optional<std::string> {
        if (pos + 4 > data.size())
            return std::nullopt;
        auto len = read_u32(pos);
        if (pos + len > data.size())
            return std::nullopt;
        std::string value = data.substr(pos, len);
        pos += len;
        return value;
    };

    std::size_t pos = 0;
    v2::actor::Message msg;
    msg.header.request_id = static_cast<v2::actor::RequestId>(read_u64(pos));
    auto source_service = read_string(pos);
    auto target_service = read_string(pos);
    if (!source_service.has_value() || !target_service.has_value()) {
        return std::nullopt;
    }
    (void)read_u32(pos); // timeout_ms
    (void)read_u32(pos); // error_code
    msg.header.trace_id = read_u64(pos);
    (void)read_u64(pos); // span_id
    msg.header.kind = static_cast<v2::actor::MessageKind>(read_u32(pos));
    msg.header.source_actor = read_u64(pos);
    msg.header.target_actor = read_u64(pos);
    msg.header.created_at = read_u64(pos);

    auto payload = read_string(pos);
    if (!payload.has_value()) {
        return std::nullopt;
    }
    msg.payload = std::move(*payload);

    return msg;
}

} // namespace v3::cluster
