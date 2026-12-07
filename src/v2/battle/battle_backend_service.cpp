// 后端为同一对局串行化输入、推进和恢复查询，同时独立回收结束实例的资源。
#include "v2/battle/battle_backend_service.h"
#include "v2/battle/battle_actor_messages.h"
#include "v2/battle/battle_instance_plugin.h"
#include "v2/battle/battle_simulation_world.h"

#include "v2/ecs/ecs_world.h"
#include "v2/gateway/battle_data_store.h"
#include "v2/persistence/replay_storage.h"
#include "v2/realtime/instance_runtime.h"
#include "v2/service/backend_envelope.h"
#include "v2/service/backend_server.h"
#include "v2/service/envelope_adapter.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <deque>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

// ─── 助手 ────────────────────────────────────────────────────────────

v2::service::BackendEnvelope make_error(int code, const std::string& reason) {
    v2::service::BackendEnvelope resp;
    resp.kind = v2::service::MessageKind::kError;
    const auto service_error =
        code == static_cast<int>(v2::service::ServiceErrorCode::kInvalidRequest)
            ? v2::service::ServiceErrorCode::kInvalidRequest
            : v2::service::ServiceErrorCode::kRejected;
    resp.error_code = static_cast<std::int32_t>(service_error);
    nlohmann::json body{
        {"status", "error"},
        {"reason", reason},
        {"detail_code", code},
    };
    resp.payload = body.dump();
    return resp;
}

v2::service::BackendEnvelope make_ok(nlohmann::json extra = {}) {
    v2::service::BackendEnvelope resp;
    resp.kind = v2::service::MessageKind::kResponse;
    nlohmann::json body{{"status", "ok"}};
    if (!extra.empty()) {
        for (auto& [key, value] : extra.items()) {
            body[key] = std::move(value);
        }
    }
    resp.payload = body.dump();
    return resp;
}

// ─── SyncCapture ────────────────────────────────────────────────────────
//
// 捕捉InstanceEvent快照和结算同步，
// 以便请求响应处理人员在调用或完成后消耗它们。

class SyncCapture {
  public:
    void store_snapshot(const std::string& instance_id, v2::realtime::Snapshot snapshot) {
        std::lock_guard<std::mutex> lock(mutex_);
        snapshots_[instance_id] = std::move(snapshot);
    }

    v2::realtime::Snapshot consume_snapshot(const std::string& instance_id) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = snapshots_.find(instance_id);
        if (it == snapshots_.end())
            return {};
        auto s = std::move(it->second);
        snapshots_.erase(it);
        return s;
    }

    void store_settlement(const std::string& instance_id, std::string settlement) {
        std::lock_guard<std::mutex> lock(mutex_);
        settlements_[instance_id] = std::move(settlement);
    }

    std::string consume_settlement(const std::string& instance_id) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = settlements_.find(instance_id);
        if (it == settlements_.end())
            return {};
        auto s = std::move(it->second);
        settlements_.erase(it);
        return s;
    }

    void erase(const std::string& instance_id) {
        std::lock_guard<std::mutex> lock(mutex_);
        snapshots_.erase(instance_id);
        settlements_.erase(instance_id);
    }

    std::pair<std::size_t, std::size_t> resource_counts() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return {snapshots_.size(), settlements_.size()};
    }

  private:
    mutable std::mutex mutex_;
    std::unordered_map<std::string, v2::realtime::Snapshot> snapshots_;
    std::unordered_map<std::string, std::string> settlements_;
};

struct CachedBattleSnapshot {
    std::uint32_t frame_number = 0;
    std::string payload;
};

struct ReplayFrameCacheEntry {
    std::uint32_t frame_number = 0;
    nlohmann::json frame;
};

struct BattleItemState {
    bool picked = false;
    std::string picked_by;
};

std::optional<std::string> speed_buff_user_from_snapshot(const nlohmann::json& snapshot) {
    if (!snapshot.contains("buffs") || !snapshot["buffs"].is_array()) {
        return std::nullopt;
    }
    for (const auto& buff : snapshot["buffs"]) {
        if (buff.value("type", "") == "speed") {
            const auto user_id = buff.value("user_id", "");
            if (!user_id.empty()) {
                return user_id;
            }
        }
    }
    return std::nullopt;
}

// ─── 快速拍摄的负载辅助器 ───────────────────────────────────────────

// 从快照负载中提取参与者的数据，
// 处理两者 BattleInstancePlugin 格式 ("participants")
// 和 TankBattlePlugin 格式 ("players").
nlohmann::json extract_participants_from_snapshot(const nlohmann::json& j) {
    // BattleInstancePlugin格式
    if (j.contains("participants"))
        return j["participants"];

    // TankBattlePlugin格式：地图 "players" 字段到普通形状
    if (j.contains("players")) {
        nlohmann::json result = nlohmann::json::array();
        for (const auto& p : j["players"]) {
            result.push_back({
                {"user_id", p.value("user_id", "")},
                {"online", p.value("online", true)},
                {"score", p.value("score", 0)},
                {"pos_x", p.value("x", 0)},
                {"pos_y", p.value("y", 0)},
                {"hp", p.value("hp", 0)},
                {"max_hp", p.value("max_hp", 0)},
                {"direction_x", p.value("direction_x", 1)},
                {"direction_y", p.value("direction_y", 0)},
            });
        }
        return result;
    }

    return nlohmann::json::array();
}

std::optional<std::string> parse_pickup_input(const std::string& input_data) {
    constexpr std::string_view prefix = "pickup:";
    if (input_data.rfind(std::string(prefix), 0) != 0) {
        return std::nullopt;
    }
    auto item_id = input_data.substr(prefix.size());
    return item_id.empty() ? std::nullopt : std::optional<std::string>(std::move(item_id));
}

} // namespace

namespace v2::battle {

class BattleBackendService::Impl {
  public:
    explicit Impl(std::uint16_t port) : port_(port) {}

    void start() {
        // 注册插件工厂
        runtime_.register_plugin("battle", []() -> std::unique_ptr<v2::realtime::InstancePlugin> {
            return std::make_unique<BattleInstancePlugin>();
        });
        // "tank_battle" 插件现在已被演示/游戏注册 tank_battle
        // / 当 BOOST_BUILD_TANK_DEMO = ON 查看演示 tank_battle_main.cpp .

        // 对同步消费的捕捉事件
        (void)runtime_.set_event_callback([this](const v2::realtime::InstanceEvent& event) {
            switch (event.type) {
            case v2::realtime::InstanceEvent::Type::kSnapshotAvailable:
                sync_capture_.store_snapshot(event.instance_id, event.snapshot);
                break;
            case v2::realtime::InstanceEvent::Type::kInstanceFinished:
                sync_capture_.store_settlement(event.instance_id, event.settlement.result_payload);
                break;
            default:
                break;
            }
        });

        v2::service::BackendServer::HandlerMap handlers;
        handlers["battle_create"] = [this](const auto& req) { return handle_battle_create(req); };
        handlers["battle_input"] = [this](const auto& req) { return handle_battle_input(req); };
        handlers["battle_state"] = [this](const auto& req) { return handle_battle_state(req); };
        handlers["replay_load"] = [this](const auto& req) { return handle_replay_load(req); };
        handlers["battle_finish"] = [this](const auto& req) { return handle_battle_finish(req); };

        server_ = std::make_unique<v2::service::BackendServer>(
            v2::service::BackendServerOptions{.port = port_, .tls_config = tls_config_},
            std::move(handlers));
        server_->start();
    }

    void stop() {
        if (server_) {
            server_->stop();
        }
    }

    std::uint16_t local_port() const {
        return server_ ? server_->local_port() : port_;
    }

    BattleBackendResourceStats resource_stats() const {
        BattleBackendResourceStats stats;
        stats.runtime_instances = runtime_.instance_count();
        const auto [pending_snapshots, pending_settlements] = sync_capture_.resource_counts();
        stats.pending_snapshots = pending_snapshots;
        stats.pending_settlements = pending_settlements;

        std::lock_guard<std::mutex> lock(frames_mutex_);
        stats.frame_states = instance_frames_.size();
        stats.last_tick_states = instance_last_tick_ms_.size();
        stats.snapshot_states = latest_snapshots_.size();
        stats.active_replays = replay_frames_.size();
        stats.completed_replays = completed_replays_.size();
        stats.item_states = battle_items_.size();
        return stats;
    }

    void set_tls_config(std::optional<v3::cluster::TlsSessionConfig> tls_config) {
        tls_config_ = std::move(tls_config);
    }

    void set_instance_type(const std::string& type) {
        instance_type_ = type;
    }

    void set_archive_store(std::unique_ptr<v2::data::CachedBattleDataStore> store) {
        archive_store_ = std::move(store);
    }

    void set_archive_path(const std::string& path) {
        auto delegate = std::make_shared<v2::gateway::JsonFileBattleDataStore>(path);
        archive_store_ =
            std::make_unique<v2::data::CachedBattleDataStore>(std::move(delegate), 100);
    }

    void set_replay_storage_dir(const std::string& path) {
        replay_storage_ = std::make_unique<v2::persistence::ReplayStorage>(path + "/replays");
    }

  private:
    std::uint16_t port_;
    std::unique_ptr<v2::service::BackendServer> server_;
    std::optional<v3::cluster::TlsSessionConfig> tls_config_;

    v2::realtime::InstanceRuntime runtime_;
    SyncCapture sync_capture_;
    std::string instance_type_ = "battle";
    std::unique_ptr<v2::data::CachedBattleDataStore> archive_store_;
    std::unique_ptr<v2::persistence::ReplayStorage> replay_storage_;
    static constexpr std::size_t kBattleInputLockStripeCount = 256;
    std::array<std::mutex, kBattleInputLockStripeCount> battle_input_mutexes_;

    // 追踪每个实例的框架号码.这是因
    // 为InstanceContext不暴露当前的框架;处理器要
    // 求它将正确的 next_frame传入tick_instance ().
    std::unordered_map<std::string, std::uint32_t> instance_frames_;
    std::unordered_map<std::string, std::int64_t> instance_last_tick_ms_;
    std::unordered_map<std::string, CachedBattleSnapshot> latest_snapshots_;
    std::unordered_map<std::string, std::vector<ReplayFrameCacheEntry>> replay_frames_;
    static constexpr std::size_t kCompletedReplayCacheLimit = 100;
    std::unordered_map<std::string, nlohmann::json> completed_replays_;
    std::deque<std::string> completed_replay_order_;
    std::unordered_map<std::string, BattleItemState> battle_items_;
    mutable std::mutex frames_mutex_;

    std::uint32_t get_instance_frame(const std::string& battle_id) {
        std::lock_guard<std::mutex> lock(frames_mutex_);
        auto it = instance_frames_.find(battle_id);
        return it != instance_frames_.end() ? it->second : 0;
    }

    void set_instance_frame(const std::string& battle_id, std::uint32_t frame) {
        std::lock_guard<std::mutex> lock(frames_mutex_);
        instance_frames_[battle_id] = frame;
    }

    bool should_tick_instance(const std::string& battle_id, std::int64_t now_ms) {
        constexpr std::int64_t kQueryDrivenTickIntervalMs = 50;
        std::lock_guard<std::mutex> lock(frames_mutex_);
        auto& last_tick_ms = instance_last_tick_ms_[battle_id];
        if (last_tick_ms > 0 && now_ms - last_tick_ms < kQueryDrivenTickIntervalMs) {
            return false;
        }
        last_tick_ms = now_ms;
        return true;
    }

    void set_latest_snapshot(const std::string& battle_id, std::uint32_t frame,
                             std::string payload) {
        std::lock_guard<std::mutex> lock(frames_mutex_);
        latest_snapshots_[battle_id] = CachedBattleSnapshot{
            .frame_number = frame,
            .payload = std::move(payload),
        };
    }

    std::optional<CachedBattleSnapshot> latest_snapshot(const std::string& battle_id) {
        std::lock_guard<std::mutex> lock(frames_mutex_);
        auto it = latest_snapshots_.find(battle_id);
        if (it == latest_snapshots_.end()) {
            return std::nullopt;
        }
        return it->second;
    }

    void append_replay_frame(const std::string& battle_id, std::uint32_t frame,
                             nlohmann::json replay_entry) {
        std::lock_guard<std::mutex> lock(frames_mutex_);
        replay_frames_[battle_id].push_back(ReplayFrameCacheEntry{
            .frame_number = frame,
            .frame = std::move(replay_entry),
        });
    }

    std::optional<nlohmann::json> active_replay_doc_locked(const std::string& battle_id) const {
        auto it = replay_frames_.find(battle_id);
        if (it == replay_frames_.end()) {
            return std::nullopt;
        }
        nlohmann::json frames = nlohmann::json::array();
        for (const auto& entry : it->second) {
            frames.push_back(entry.frame);
        }
        return nlohmann::json{
            {"battle_id", battle_id},
            {"frame_count", it->second.size()},
            {"frames", std::move(frames)},
        };
    }

    std::optional<nlohmann::json> replay_doc(const std::string& battle_id) const {
        std::lock_guard<std::mutex> lock(frames_mutex_);
        if (auto active = active_replay_doc_locked(battle_id)) {
            return active;
        }
        auto completed = completed_replays_.find(battle_id);
        if (completed == completed_replays_.end()) {
            return std::nullopt;
        }
        return completed->second;
    }

    std::optional<nlohmann::json> release_instance_resources(const std::string& battle_id) {
        runtime_.destroy_instance(battle_id);
        sync_capture_.erase(battle_id);

        std::optional<nlohmann::json> replay;
        {
            std::lock_guard<std::mutex> lock(frames_mutex_);
            replay = active_replay_doc_locked(battle_id);
            if (replay.has_value()) {
                auto existing = completed_replays_.find(battle_id);
                if (existing != completed_replays_.end()) {
                    auto order = std::find(completed_replay_order_.begin(),
                                           completed_replay_order_.end(), battle_id);
                    if (order != completed_replay_order_.end()) {
                        completed_replay_order_.erase(order);
                    }
                }
                completed_replays_[battle_id] = *replay;
                completed_replay_order_.push_back(battle_id);
                while (completed_replay_order_.size() > kCompletedReplayCacheLimit) {
                    completed_replays_.erase(completed_replay_order_.front());
                    completed_replay_order_.pop_front();
                }
            }

            replay_frames_.erase(battle_id);
            instance_frames_.erase(battle_id);
            instance_last_tick_ms_.erase(battle_id);
            latest_snapshots_.erase(battle_id);
            battle_items_.erase(battle_id);
        }

        if (replay.has_value() && replay_storage_) {
            try {
                if (!replay_storage_->store_replay(battle_id, *replay)) {
                    std::cout << "v2_battle_backend: replay persistence queue rejected battle "
                              << battle_id << std::endl;
                }
            } catch (const std::exception& e) {
                std::cout << "v2_battle_backend: failed to persist replay for " << battle_id << ": "
                          << e.what() << std::endl;
            }
        }
        return replay;
    }

    nlohmann::json item_id_for(const std::string& battle_id) const {
        return "boost_" + battle_id;
    }

    nlohmann::json item_snapshot_for(const std::string& battle_id,
                                     std::optional<std::string> pickup_user_id = std::nullopt) {
        std::lock_guard<std::mutex> lock(frames_mutex_);
        auto& state = battle_items_[battle_id];
        const auto item_id = item_id_for(battle_id).get<std::string>();
        nlohmann::json items = nlohmann::json::array();
        nlohmann::json events = nlohmann::json::array();
        nlohmann::json buffs = nlohmann::json::array();

        if (pickup_user_id.has_value() && !state.picked) {
            state.picked = true;
            state.picked_by = *pickup_user_id;
            events.push_back({
                {"type", "item_pickup"},
                {"actor", *pickup_user_id},
                {"item_id", item_id},
                {"item_type", "speed"},
                {"buff_type", "speed"},
                {"remaining_ticks", 90},
            });
        }

        if (!state.picked) {
            items.push_back({
                {"id", item_id},
                {"type", "speed"},
                {"x", 3},
                {"y", 2},
                {"remaining_ticks", 600},
            });
        } else {
            buffs.push_back({
                {"user_id", state.picked_by},
                {"type", "speed"},
                {"remaining_ticks", 90},
            });
        }

        return nlohmann::json{
            {"items", std::move(items)},
            {"events", std::move(events)},
            {"buffs", std::move(buffs)},
        };
    }

    void apply_speed_buff_if_present(nlohmann::json& snapshot) {
        const auto buff_user = speed_buff_user_from_snapshot(snapshot);
        if (!buff_user.has_value() || !snapshot.contains("participants") ||
            !snapshot["participants"].is_array()) {
            return;
        }
        for (auto& participant : snapshot["participants"]) {
            if (participant.value("user_id", "") == *buff_user) {
                participant["speed_multiplier"] = 2;
            }
        }
    }

    void enrich_snapshot_with_items(nlohmann::json& snapshot, const std::string& battle_id,
                                    std::optional<std::string> pickup_user_id = std::nullopt) {
        auto item_state = item_snapshot_for(battle_id, std::move(pickup_user_id));
        snapshot["items"] = std::move(item_state["items"]);
        snapshot["buffs"] = std::move(item_state["buffs"]);
        if (snapshot.contains("events") && snapshot["events"].is_array()) {
            for (auto& event : item_state["events"]) {
                snapshot["events"].push_back(std::move(event));
            }
        } else {
            snapshot["events"] = std::move(item_state["events"]);
        }
    }

    // ─── 处理器：battle_create ─────────────────────────────────────

    v2::service::BackendEnvelope handle_battle_create(const v2::service::BackendEnvelope& request) {
        auto decoded = v2::service::decode_handler_payload(request);
        if (!decoded.has_value() || !decoded->payload.is_object() ||
            !decoded->payload.contains("battle_id") || !decoded->payload.contains("room_id") ||
            !decoded->payload.contains("player_ids")) {
            return make_error(-1004, "invalid_json");
        }
        const auto& doc = decoded->payload;

        std::string battle_id = doc["battle_id"].get<std::string>();
        std::string room_id = doc["room_id"].get<std::string>();
        auto player_ids_json = doc["player_ids"];
        std::uint32_t max_frames = doc.value("max_frames", 0);

        if (battle_id.empty() || room_id.empty()) {
            return make_error(-1004, "empty_fields");
        }
        if (!player_ids_json.is_array() || player_ids_json.size() < 2) {
            return make_error(-1004, "need_at_least_two_players");
        }

        std::vector<v2::realtime::PlayerContext> players;
        for (const auto& pid : player_ids_json) {
            v2::realtime::PlayerContext player;
            player.user_id = pid.get<std::string>();
            players.push_back(std::move(player));
        }

        const bool duplicate_before_create = runtime_.contains_instance(battle_id);

        // 通过 InstanceRuntime创建实例
        auto instance_id = runtime_.create_instance(battle_id, room_id, instance_type_, players,
                                                    33, // 示例：tick_interval_ms (~30 Hz)
                                                    max_frames,
                                                    30000); // resume_window_ms

        if (instance_id.empty()) {
            const auto active_instances = runtime_.instance_count();
            const auto instance_capacity = runtime_.instance_capacity();
            const bool duplicate = duplicate_before_create || runtime_.contains_instance(battle_id);
            const std::string reason = duplicate ? "battle_already_exists"
                                       : active_instances >= instance_capacity
                                           ? "battle_capacity_reached"
                                           : "battle_create_failed";
            std::cout << "v2_battle_backend: create failed battle_id=" << battle_id
                      << " reason=" << reason << " active_instances=" << active_instances
                      << " capacity=" << instance_capacity << std::endl;
            return make_error(-2004, reason);
        }

        set_instance_frame(battle_id, 0);

        // 设置档案存储器，试图加载档案快照
        if (archive_store_) {
            try {
                auto snapshot = archive_store_->load_snapshot(battle_id);
                if (snapshot.has_value() && !snapshot->empty()) {
                    std::cout << "v2_battle_backend: restored snapshot for battle " << battle_id
                              << std::endl;
                }
            } catch (const std::exception& e) {
                std::cout << "v2_battle_backend: failed to load archive for battle " << battle_id
                          << ": " << e.what() << std::endl;
            }
        }

        nlohmann::json push{
            {"kind", "battle_started"},
            {"battle_id", battle_id},
            {"room_id", room_id},
            {"player_ids", player_ids_json},
        };

        auto resp = make_ok({
            {"battle_id", battle_id},
            {"room_id", room_id},
            {"player_ids", player_ids_json},
            {"push_to_sessions", nlohmann::json::array({std::move(push)})},
        });
        return v2::service::wrap_typed_response_if_needed(
            decoded->typed_request, std::move(resp),
            v3::proto::EnvelopeMessageKind::kBattleCreateResponse);
    }

    // ─── 处理器：battle_input ──────────────────────────────────────

    v2::service::BackendEnvelope handle_battle_input(const v2::service::BackendEnvelope& request) {
        auto decoded = v2::service::decode_handler_payload(request);
        if (!decoded.has_value() || !decoded->payload.is_object() ||
            !decoded->payload.contains("user_id") || !decoded->payload.contains("battle_id") ||
            !decoded->payload.contains("input_data")) {
            return make_error(-1004, "invalid_json");
        }
        const auto& doc = decoded->payload;

        std::string user_id = doc["user_id"].get<std::string>();
        std::string battle_id = doc["battle_id"].get<std::string>();
        std::string input_data = doc["input_data"].get<std::string>();
        const auto score = doc.value("score", std::int64_t{0});
        const auto submitted_frame = doc.value("submitted_frame", std::uint32_t{0});
        const auto pickup_item_id = parse_pickup_input(input_data);

        // 在一场战役中，输入和框架进步必须保持顺序，
        // 但无关的战斗不能排队在整个过程后面。
        auto& input_mutex = battle_input_mutexes_[std::hash<std::string>{}(battle_id) %
                                                  battle_input_mutexes_.size()];
        std::scoped_lock input_lock(input_mutex);

        // 首先找到实例来检查存在
        if (!runtime_.contains_instance(battle_id)) {
            return make_error(-2003, "battle_not_found");
        }

        // 构建和提交输入
        v2::realtime::InputEnvelope input;
        input.instance_id = battle_id;
        input.user_id = user_id;
        input.payload = input_data;
        input.score = score;
        input.submitted_frame = submitted_frame;

        auto input_result = runtime_.process_input_immediate(input);
        if (!input_result.accepted) {
            return make_error(-3002, input_result.reject_reason);
        }

        // 通过一个框标记实例
        auto current_frame = get_instance_frame(battle_id);
        auto next_frame = current_frame + 1;

        auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count();

        auto tick_stats = runtime_.tick_instance(battle_id, next_frame, now_ms);

        set_instance_frame(battle_id, tick_stats.frame_number);

        // 获取事件回调的快照
        auto snapshot = sync_capture_.consume_snapshot(battle_id);
        auto snapshot_json = nlohmann::json::parse(snapshot.payload, nullptr, false);
        if (!snapshot_json.is_discarded()) {
            const auto expected_item_id = item_id_for(battle_id).get<std::string>();
            enrich_snapshot_with_items(snapshot_json, battle_id,
                                       pickup_item_id == expected_item_id
                                           ? std::optional<std::string>(user_id)
                                           : std::nullopt);
            apply_speed_buff_if_present(snapshot_json);
            snapshot.payload = snapshot_json.dump();
            set_latest_snapshot(battle_id, tick_stats.frame_number, snapshot.payload);
        } else if (!snapshot.payload.empty()) {
            set_latest_snapshot(battle_id, tick_stats.frame_number, snapshot.payload);
        }
        nlohmann::json replay_entry = {
            {"battle_id", battle_id},
            {"frame_number", tick_stats.frame_number},
            {"timestamp", now_ms},
        };
        if (!snapshot_json.is_discarded()) {
            replay_entry["snapshot"] = snapshot_json;
        }
        append_replay_frame(battle_id, tick_stats.frame_number, replay_entry);

        // 建立推进活动
        nlohmann::json pushes = nlohmann::json::array();

        nlohmann::json frame_push{
            {"kind", "frame_advanced"},
            {"battle_id", battle_id},
            {"frame_number", tick_stats.frame_number},
            {"trigger", "input:" + user_id + ":" + std::to_string(input_result.ack_seq)},
        };

        // 通过快照负载进行参与状态的丰富
        auto participants = snapshot_json.is_discarded()
                                ? nlohmann::json::array()
                                : extract_participants_from_snapshot(snapshot_json);
        if (!participants.empty()) {
            frame_push["participants"] = std::move(participants);
        }
        if (!snapshot_json.is_discarded()) {
            if (snapshot_json.contains("items")) {
                frame_push["items"] = snapshot_json["items"];
            }
            if (snapshot_json.contains("events")) {
                frame_push["events"] = snapshot_json["events"];
            }
            if (snapshot_json.contains("buffs")) {
                frame_push["buffs"] = snapshot_json["buffs"];
            }
            if (snapshot_json.contains("bullets")) {
                frame_push["bullets"] = snapshot_json["bullets"];
            }
        }
        pushes.push_back(std::move(frame_push));

        // 如果 帧触发了终点，请按 battle_finished
        if (tick_stats.should_finish) {
            auto settlement_str = sync_capture_.consume_settlement(battle_id);

            nlohmann::json finish_push{
                {"kind", "battle_finished"},
                {"battle_id", battle_id},
                {"reason", "finished"},
                {"total_frames", tick_stats.frame_number},
            };

            if (!settlement_str.empty()) {
                auto s = nlohmann::json::parse(settlement_str, nullptr, false);
                if (!s.is_discarded()) {
                    if (s.contains("winner_user_id") && !s["winner_user_id"].is_null()) {
                        finish_push["winner_user_id"] = s["winner_user_id"];
                    }
                    if (s.contains("scores")) {
                        finish_push["scores"] = s["scores"];
                    }
                    if (s.contains("reason") && s["reason"].is_string()) {
                        finish_push["reason"] = s["reason"];
                    }
                }
            }

            pushes.push_back(std::move(finish_push));

            // 如果配置了档案存储器，档案最终状态
            if (archive_store_) {
                try {
                    archive_store_->save_snapshot(battle_id, snapshot.payload);
                    if (!settlement_str.empty()) {
                        archive_store_->save_result(battle_id, settlement_str);
                    }
                    std::cout << "v2_battle_backend: archived battle " << battle_id << " ("
                              << tick_stats.frame_number << " frames)" << std::endl;
                } catch (const std::exception& e) {
                    std::cout << "v2_battle_backend: failed to archive battle " << battle_id << ": "
                              << e.what() << std::endl;
                }
            }

            release_instance_resources(battle_id);
        }

        auto resp = make_ok({
            {"battle_id", battle_id},
            {"input_seq", input_result.ack_seq},
            {"frame_number", tick_stats.frame_number},
            {"should_finish", tick_stats.should_finish},
            {"push_to_sessions", std::move(pushes)},
        });

        return v2::service::wrap_typed_response_if_needed(
            decoded->typed_request, std::move(resp),
            v3::proto::EnvelopeMessageKind::kBattleInputResponse);
    }

    // ─── 处理器：battle_state ──────────────────────────────────────

    v2::service::BackendEnvelope handle_battle_state(const v2::service::BackendEnvelope& request) {
        auto decoded = v2::service::decode_handler_payload(request);
        if (!decoded.has_value() || !decoded->payload.is_object() ||
            !decoded->payload.contains("battle_id")) {
            return make_error(-1004, "invalid_json");
        }
        const auto& doc = decoded->payload;

        const auto battle_id = doc["battle_id"].get<std::string>();
        if (battle_id.empty()) {
            return make_error(-1004, "empty_battle_id");
        }

        auto& input_mutex = battle_input_mutexes_[std::hash<std::string>{}(battle_id) %
                                                  battle_input_mutexes_.size()];
        std::scoped_lock input_lock(input_mutex);

        const bool instance_found = runtime_.contains_instance(battle_id);
        auto frame_number = get_instance_frame(battle_id);
        std::optional<CachedBattleSnapshot> cached;
        bool should_release = false;
        std::string settlement_str;
        const bool snapshot_only = doc.value("snapshot_only", false);
        if (snapshot_only) {
            // 首帧前也能生成恢复快照，由实时运行时确认该玩家属于对局。
            auto snapshot = runtime_.get_resume_snapshot(battle_id, doc.value("user_id", ""));
            if (snapshot.payload.empty())
                return make_error(-2003, "battle_snapshot_unavailable");
            auto payload = nlohmann::json::parse(snapshot.payload, nullptr, false);
            if (payload.is_object()) {
                enrich_snapshot_with_items(payload, battle_id);
                snapshot.payload = payload.dump();
            }
            cached = CachedBattleSnapshot{.frame_number = frame_number,
                                          .payload = std::move(snapshot.payload)};
        } else if (instance_found) {
            // 带对局 ID 的常规状态查询沿用按时钟推进帧的行为。
            const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::system_clock::now().time_since_epoch())
                                    .count();
            if (should_tick_instance(battle_id, now_ms)) {
                const auto next_frame = frame_number + 1;
                const auto tick_stats = runtime_.tick_instance(battle_id, next_frame, now_ms);
                frame_number = tick_stats.frame_number;
                should_release = tick_stats.should_finish;
                set_instance_frame(battle_id, frame_number);

                auto snapshot = sync_capture_.consume_snapshot(battle_id);
                auto payload = nlohmann::json::parse(snapshot.payload, nullptr, false);
                if (!payload.is_discarded()) {
                    enrich_snapshot_with_items(payload, battle_id);
                    apply_speed_buff_if_present(payload);
                    snapshot.payload = payload.dump();
                    set_latest_snapshot(battle_id, frame_number, snapshot.payload);
                } else if (!snapshot.payload.empty()) {
                    set_latest_snapshot(battle_id, frame_number, snapshot.payload);
                }
            }
        }
        if (!snapshot_only)
            cached = latest_snapshot(battle_id);
        if (should_release) {
            settlement_str = sync_capture_.consume_settlement(battle_id);
            if (archive_store_ && cached.has_value()) {
                try {
                    archive_store_->save_snapshot(battle_id, cached->payload);
                    if (!settlement_str.empty()) {
                        archive_store_->save_result(battle_id, settlement_str);
                    }
                } catch (const std::exception& e) {
                    std::cout << "v2_battle_backend: failed to archive finished battle "
                              << battle_id << ": " << e.what() << std::endl;
                }
            }
            release_instance_resources(battle_id);
        }
        if (!instance_found && !cached.has_value()) {
            return make_error(-2003, "battle_not_found");
        }

        nlohmann::json state{
            {"kind", "frame_advanced"},
            {"battle_id", battle_id},
            {"frame_number", frame_number},
            {"is_resume", true},
        };

        if (cached.has_value() && !cached->payload.empty()) {
            auto payload = nlohmann::json::parse(cached->payload, nullptr, false);
            if (!payload.is_discarded()) {
                apply_speed_buff_if_present(payload);
                auto participants = extract_participants_from_snapshot(payload);
                if (!participants.empty()) {
                    state["participants"] = std::move(participants);
                }
                state["snapshot"] = std::move(payload);
            }
        }

        auto resp = make_ok({
            {"battle_id", battle_id},
            {"frame_number", frame_number},
            {"snapshot", std::move(state)},
        });
        return v2::service::wrap_typed_response_if_needed(
            decoded->typed_request, std::move(resp),
            v3::proto::EnvelopeMessageKind::kBattleStateResponse);
    }

    // ─── 处理器：battle_finish ─────────────────────────────────────

    v2::service::BackendEnvelope handle_battle_finish(const v2::service::BackendEnvelope& request) {
        auto decoded = v2::service::decode_handler_payload(request);
        if (!decoded.has_value() || !decoded->payload.is_object() ||
            !decoded->payload.contains("user_id") || !decoded->payload.contains("battle_id")) {
            return make_error(-1004, "invalid_json");
        }
        const auto& doc = decoded->payload;

        std::string user_id = doc["user_id"].get<std::string>();
        std::string battle_id = doc["battle_id"].get<std::string>();
        bool has_reason = doc.contains("reason");

        auto& input_mutex = battle_input_mutexes_[std::hash<std::string>{}(battle_id) %
                                                  battle_input_mutexes_.size()];
        std::scoped_lock input_lock(input_mutex);

        // 要求运行时完成实例
        // finish_instance () 的调用build_settlement
        // () 并同步发射kInstanceFinished事件，
        // 因此结算将立即供消费。
        runtime_.finish_instance(battle_id, v2::realtime::FinishReason::kUserRequested);

        // 消耗事件回调捕获的结算
        auto settlement_str = sync_capture_.consume_settlement(battle_id);
        auto total_frames = get_instance_frame(battle_id);
        release_instance_resources(battle_id);

        // 如果配置了档案存储器，档案最终状态
        if (archive_store_) {
            try {
                if (!settlement_str.empty()) {
                    archive_store_->save_result(battle_id, settlement_str);
                }
                std::cout << "v2_battle_backend: archived battle " << battle_id << " from finish ("
                          << total_frames << " frames)" << std::endl;
            } catch (const std::exception& e) {
                std::cout << "v2_battle_backend: failed to archive battle " << battle_id << ": "
                          << e.what() << std::endl;
            }
        }

        nlohmann::json push{
            {"kind", "battle_finished"},
            {"battle_id", battle_id},
            {"reason", has_reason ? "user_requested" : "finished"},
            {"total_frames", total_frames},
        };

        if (!settlement_str.empty()) {
            auto s = nlohmann::json::parse(settlement_str, nullptr, false);
            if (!s.is_discarded()) {
                if (s.contains("winner_user_id") && !s["winner_user_id"].is_null()) {
                    push["winner_user_id"] = s["winner_user_id"];
                }
                if (s.contains("scores")) {
                    push["scores"] = s["scores"];
                }
                if (s.contains("reason") && s["reason"].is_string()) {
                    push["reason"] = s["reason"];
                }
            }
        }

        auto resp = make_ok({
            {"battle_id", battle_id},
            {"reason", push["reason"]},
            {"total_frames", total_frames},
            {"push_to_sessions", nlohmann::json::array({std::move(push)})},
        });
        return v2::service::wrap_typed_response_if_needed(
            decoded->typed_request, std::move(resp),
            v3::proto::EnvelopeMessageKind::kBattleFinishResponse);
    }

    // ─── 处理器：replay_load ───────────────────────────────────────

    v2::service::BackendEnvelope handle_replay_load(const v2::service::BackendEnvelope& request) {
        auto decoded = v2::service::decode_handler_payload(request);
        if (!decoded.has_value() || !decoded->payload.is_object() ||
            !decoded->payload.contains("battle_id")) {
            return make_error(-1004, "invalid_json");
        }
        const auto& doc = decoded->payload;

        const auto battle_id = doc["battle_id"].get<std::string>();
        if (battle_id.empty()) {
            return make_error(-1004, "empty_battle_id");
        }

        if (replay_storage_) {
            replay_storage_->flush();
            if (auto stored = replay_storage_->get_replay(battle_id)) {
                auto resp = make_ok({
                    {"battle_id", battle_id},
                    {"replay", std::move(*stored)},
                });
                return v2::service::wrap_typed_response_if_needed(
                    decoded->typed_request, std::move(resp),
                    v3::proto::EnvelopeMessageKind::kReplayLoadResponse);
            }
        }

        if (auto cached = replay_doc(battle_id)) {
            auto resp = make_ok({
                {"battle_id", battle_id},
                {"replay", std::move(*cached)},
            });
            return v2::service::wrap_typed_response_if_needed(
                decoded->typed_request, std::move(resp),
                v3::proto::EnvelopeMessageKind::kReplayLoadResponse);
        }

        return make_error(-2003, "replay_not_found");
    }
};

BattleBackendService::BattleBackendService(std::uint16_t port)
    : impl_(std::make_unique<Impl>(port)) {}

BattleBackendService::~BattleBackendService() = default;

void BattleBackendService::start() {
    impl_->start();
}
void BattleBackendService::stop() {
    impl_->stop();
}
std::uint16_t BattleBackendService::local_port() const {
    return impl_->local_port();
}
BattleBackendResourceStats BattleBackendService::resource_stats() const {
    return impl_->resource_stats();
}

void BattleBackendService::set_tls_config(std::optional<v3::cluster::TlsSessionConfig> tls_config) {
    impl_->set_tls_config(std::move(tls_config));
}

void BattleBackendService::set_instance_type(const std::string& type) {
    impl_->set_instance_type(type);
}

void BattleBackendService::set_archive_store(
    std::unique_ptr<v2::data::CachedBattleDataStore> store) {
    impl_->set_archive_store(std::move(store));
}

void BattleBackendService::set_archive_path(const std::string& path) {
    impl_->set_archive_path(path);
}

void BattleBackendService::set_replay_storage_dir(const std::string& path) {
    impl_->set_replay_storage_dir(path);
}

} // namespace v2::battle
