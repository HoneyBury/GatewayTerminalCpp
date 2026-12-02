// 提交与查询在这里选择单机 Redis、内存或 Raft 路径，保留各模式的成功与重放语义。
// v2.3.0 G2: In-memory sorted-set leaderboard backend service.
// v3.2.0: Optional Redis backend via RedisLeaderboard.
// Supports score submission, Top-K queries, and rank lookup.

#include "v2/leaderboard/leaderboard_service.h"
#include "v2/service/backend_connection.h"
#include "v2/service/backend_server.h"
#include "v2/service/backend_service_error_codes.h"
#include "v2/service/envelope_adapter.h"
#include "v3/cluster/raft_command_codec.h"
#include "v3/cluster/raft_node.h"
#include "v3/persistence/redis_event_store.h"
#include "v3/persistence/redis_leaderboard.h"

#include <spdlog/spdlog.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace v2::leaderboard {

namespace {

// Custom comparator: higher score first, then by user_id for stability.
struct ScoreCompare {
    bool operator()(const std::pair<std::int64_t, std::string>& a,
                    const std::pair<std::int64_t, std::string>& b) const {
        if (a.first != b.first)
            return a.first > b.first; // descending score
        return a.second < b.second;   // ascending user_id for tiebreak
    }
};

// ── SortedSet ───────────────────────────────────────────────────────────

class SortedSet {
  public:
    std::optional<std::int64_t> submit(const std::string& user_id, const std::string& display_name,
                                       std::int64_t score, bool keep_highest = false) {
        std::lock_guard lock(mutex_);
        // 在同一把锁下比较并更新，避免较低分的自动结算覆盖较高分。
        const auto old = user_scores_.find(user_id);
        const auto previous = old == user_scores_.end() ? 0 : old->second;
        if (old != user_scores_.end()) {
            if (keep_highest && score <= previous)
                return std::nullopt;
            sorted_.erase({previous, user_id});
        }
        user_scores_[user_id] = score;
        sorted_.insert({score, user_id});
        if (!display_name.empty()) {
            display_names_[user_id] = display_name;
        }
        return previous;
    }

    std::vector<LeaderboardEntry> top_k(std::size_t k) const {
        std::lock_guard lock(mutex_);
        std::vector<LeaderboardEntry> result;
        std::int64_t rank = 1;
        for (const auto& [score, user_id] : sorted_) {
            if (result.size() >= k)
                break;
            LeaderboardEntry entry;
            entry.user_id = user_id;
            entry.score = score;
            entry.rank = rank++;
            auto name_it = display_names_.find(user_id);
            if (name_it != display_names_.end())
                entry.display_name = name_it->second;
            result.push_back(entry);
        }
        return result;
    }

    std::optional<LeaderboardEntry> rank_of(const std::string& user_id) const {
        std::lock_guard lock(mutex_);
        auto score_it = user_scores_.find(user_id);
        if (score_it == user_scores_.end())
            return std::nullopt;

        LeaderboardEntry entry;
        entry.user_id = user_id;
        entry.score = score_it->second;

        std::int64_t rank = 1;
        for (const auto& [s, uid] : sorted_) {
            if (uid == user_id) {
                entry.rank = rank;
                break;
            }
            ++rank;
        }

        auto name_it = display_names_.find(user_id);
        if (name_it != display_names_.end())
            entry.display_name = name_it->second;
        return entry;
    }

    void clear() {
        std::lock_guard lock(mutex_);
        sorted_.clear();
        user_scores_.clear();
        display_names_.clear();
    }

    std::size_t size() const {
        std::lock_guard lock(mutex_);
        return sorted_.size();
    }

  private:
    mutable std::mutex mutex_;
    std::multiset<std::pair<std::int64_t, std::string>, ScoreCompare> sorted_;
    std::map<std::string, std::int64_t> user_scores_;
    std::map<std::string, std::string> display_names_;
};

auto make_raft_rpc_sender() {
    return [](const v3::cluster::RaftNodeId& target, const std::string& data) -> std::string {
        if (target.host.empty() || target.port == 0) {
            return {};
        }

        std::string message_type;
        try {
            message_type =
                v3::cluster::raft_rpc_message_type(v3::cluster::detect_raft_rpc_kind(data));
        } catch (const std::exception&) {
            return {};
        }

        v2::service::BackendConnectionOptions options;
        options.host = target.host;
        options.port = target.port;
        options.timeout = std::chrono::milliseconds(1000);
        options.connect_timeout = std::chrono::milliseconds(500);
        v2::service::BackendConnection conn(std::move(options));
        if (!conn.connect()) {
            return {};
        }

        v2::service::BackendEnvelope request;
        request.target_service = v2::service::ServiceId::kGateway;
        request.kind = v2::service::MessageKind::kRequest;
        request.message_type = message_type;
        request.payload = data;

        auto response = conn.send_request(std::move(request));
        if (!response || response->kind != v2::service::MessageKind::kResponse) {
            return {};
        }
        return response->payload;
    };
}

std::string make_submit_command(const std::string& user_id, const std::string& display_name,
                                std::int64_t score, const std::string& settlement_id,
                                v3::cluster::RaftWireFormat format) {
    // 自动结算使用独立命令携带幂等键，历史提交日志仍按直接更新分数的规则重放。
    return v3::cluster::serialize_raft_command(
        v3::cluster::RaftCommand{
            .kind = settlement_id.empty() ? v3::cluster::RaftCommandKind::kLeaderboardSubmit
                                          : v3::cluster::RaftCommandKind::kLeaderboardSettle,
            .user_id = user_id,
            .display_name = display_name,
            .score = score,
            .settlement_id = settlement_id,
        },
        format);
}

} // namespace

// ── Implementation ──────────────────────────────────────────────────────

class LeaderboardService::Impl {
  public:
    explicit Impl(std::uint16_t port) : port_(port) {}

    void start() {
        if (raft_config_.leaderboard_settlement_enabled && !raft_config_.peers.empty()) {
            // 重放必须从空状态开始，避免已见过的幂等键跳过前序日志。
            std::lock_guard lock(raft_settlement_mutex_);
            leaderboard_.clear();
            raft_settlements_.clear();
            applied_idempotency_keys_.clear();
        } else {
            try_auto_connect_redis();
        }

        v2::service::BackendServer::HandlerMap handlers;
        handlers["leaderboard_submit"] = [this](const auto& req) { return handle_submit(req); };
        handlers["leaderboard_top"] = [this](const auto& req) { return handle_top(req); };
        handlers["leaderboard_rank"] = [this](const auto& req) { return handle_rank(req); };
        handlers["raft_request_vote"] = [this](const auto& req) {
            return handle_raft_request_vote(req);
        };
        handlers["raft_append_entries"] = [this](const auto& req) {
            return handle_raft_append_entries(req);
        };
        handlers["raft_capabilities"] = [this](const auto& req) {
            return handle_raft_capabilities(req);
        };

        server_ = std::make_unique<v2::service::BackendServer>(
            v2::service::BackendServerOptions{.port = port_, .tls_config = tls_config_},
            std::move(handlers));

        try {
            if (!raft_config_.node_id.empty() && !raft_config_.peers.empty()) {
                raft_node_ = std::make_unique<v3::cluster::RaftNode>(raft_config_);
                raft_node_->set_rpc_sender(make_raft_rpc_sender());
                raft_node_->on_become_leader([this]() { leader_.store(true); });
                raft_node_->on_step_down([this]() { leader_.store(false); });
                raft_node_->on_apply(
                    [this](std::uint64_t /*index*/, const v3::cluster::LogEntry& entry) {
                        return apply_raft_entry(entry.command);
                    });
                raft_node_->start();
            }

            server_->start();
            if (raft_node_)
                raft_node_->refresh_peer_capabilities();
        } catch (...) {
            if (raft_node_)
                raft_node_->stop();
            if (server_)
                server_->stop();
            throw;
        }
    }

    void stop() {
        if (raft_node_)
            raft_node_->stop();
        if (server_)
            server_->stop();
    }
    std::uint16_t local_port() const {
        return server_ ? server_->local_port() : port_;
    }

    void set_redis_leaderboard(std::shared_ptr<v3::persistence::RedisLeaderboard> redis_lb) {
        redis_lb_ = std::move(redis_lb);
    }

    void set_redis_event_store(std::shared_ptr<v3::persistence::RedisEventStore> event_store) {
        event_store_ = std::move(event_store);
    }

    void set_raft_config(v3::cluster::RaftConfig config) {
        raft_config_ = std::move(config);
    }

    [[nodiscard]] bool is_raft_leader() const {
        return raft_node_ && raft_node_->is_leader();
    }

    // v3.4.0: Non-leader redirect with leader hint.
    std::string get_leader_hint() const {
        if (!raft_node_)
            return {};
        auto lid = raft_node_->leader_id();
        if (lid.empty())
            return {};
        for (const auto& peer : raft_config_.peers) {
            if (peer.id == lid) {
                return "{\"leader_id\":\"" + lid + "\",\"leader_host\":\"" + peer.host +
                       "\",\"leader_port\":" + std::to_string(peer.port) + "}";
            }
        }
        return "{\"leader_id\":\"" + lid + "\"}";
    }

    void set_tls_config(std::optional<v3::cluster::TlsSessionConfig> tls_config) {
        tls_config_ = std::move(tls_config);
    }

    // Try auto-connect Redis on startup, falling back to in-memory if unconfigured.
    void try_auto_connect_redis() {
        if (redis_lb_)
            return; // already configured explicitly

        const char* disable_env = std::getenv("BOOST_DISABLE_REDIS_AUTO_CONNECT");
        if (disable_env && std::string(disable_env) != "0") {
            SPDLOG_INFO("LeaderboardService: Redis auto-connect disabled, "
                        "using in-memory storage");
            return;
        }

        const char* host_env = std::getenv("BOOST_REDIS_HOST");
        const char* port_env = std::getenv("BOOST_REDIS_PORT");
        std::string host = host_env ? host_env : "127.0.0.1";
        int port = port_env ? std::stoi(port_env) : 6379;

        try {
            v3::persistence::RedisConnectionPool::Config pool_cfg;
            pool_cfg.redis.host = host;
            pool_cfg.redis.port = static_cast<std::uint16_t>(port);
            pool_cfg.max_size = 4;

            auto pool = std::make_shared<v3::persistence::RedisConnectionPool>(pool_cfg);
            auto conn = pool->acquire();
            if (!conn) {
                SPDLOG_WARN("LeaderboardService: Redis not available at {}:{}, "
                            "using in-memory storage",
                            host, port);
                return;
            }
            conn = {}; // release connection back to pool

            v3::persistence::RedisLeaderboard::Config lb_cfg;
            lb_cfg.redis.host = host;
            lb_cfg.redis.port = static_cast<std::uint16_t>(port);
            lb_cfg.key = "lb:global";
            redis_lb_ =
                std::make_shared<v3::persistence::RedisLeaderboard>(lb_cfg, std::move(pool));
            SPDLOG_INFO("LeaderboardService: Redis connected at {}:{}, "
                        "using Redis backend",
                        host, port);

            // Also set up event store
            v3::persistence::RedisEventStore::Config es_cfg;
            es_cfg.redis.host = host;
            es_cfg.redis.port = static_cast<std::uint16_t>(port);
            es_cfg.key_prefix = "es";
            event_store_ = std::make_shared<v3::persistence::RedisEventStore>(es_cfg);
            SPDLOG_INFO("LeaderboardService: Redis event store connected");
        } catch (const std::exception& e) {
            SPDLOG_WARN("LeaderboardService: Redis connection failed ({}), "
                        "using in-memory storage",
                        e.what());
        }
    }

  private:
    std::uint16_t port_;
    std::unique_ptr<v2::service::BackendServer> server_;
    std::optional<v3::cluster::TlsSessionConfig> tls_config_;
    SortedSet leaderboard_;
    std::shared_ptr<v3::persistence::RedisLeaderboard> redis_lb_;
    std::shared_ptr<v3::persistence::RedisEventStore> event_store_;
    v3::cluster::RaftConfig raft_config_;
    std::unique_ptr<v3::cluster::RaftNode> raft_node_;
    std::atomic<bool> leader_{false};
    std::mutex event_store_mutex_;
    std::mutex idempotency_mutex_;
    std::set<std::string> applied_idempotency_keys_;
    std::mutex raft_settlement_mutex_;
    std::set<std::string> raft_settlements_;

    // 启用后，读请求使用已提交日志重建的榜单，Redis 仅参与原有存储模式。
    bool raft_owns_leaderboard() const {
        return raft_node_ && raft_config_.leaderboard_settlement_enabled;
    }

    v2::service::BackendEnvelope make_response(nlohmann::json body) {
        v2::service::BackendEnvelope resp;
        resp.kind = v2::service::MessageKind::kResponse;
        resp.payload = body.dump();
        return resp;
    }

    v2::service::BackendEnvelope make_error(int code, const std::string& reason) {
        v2::service::BackendEnvelope resp;
        resp.kind = v2::service::MessageKind::kError;
        resp.error_code = code;
        resp.payload = nlohmann::json{{"status", "error"}, {"reason", reason}}.dump();
        return resp;
    }

    v2::service::BackendEnvelope handle_submit(const v2::service::BackendEnvelope& req) {
        auto decoded = v2::service::decode_handler_payload(req);
        if (!decoded.has_value() || !decoded->payload.is_object()) {
            return make_error(-1004, "invalid_json");
        }
        const auto& doc = decoded->payload;

        const std::string user_id = doc.value("user_id", "");
        const std::string display_name = doc.value("display_name", "");
        const std::int64_t score = doc.value("score", 0);
        const std::string idempotency_key = doc.value("idempotency_key", "");
        const bool keep_highest = doc.value("source", "") == "battle_settlement";

        if (user_id.empty())
            return make_error(-1004, "empty_user_id");

        const auto reply = [&](nlohmann::json body) {
            return v2::service::wrap_typed_response_if_needed(
                decoded->typed_request, make_response(std::move(body)),
                v3::proto::EnvelopeMessageKind::kLeaderboardSubmitResponse);
        };

        if (redis_lb_ && !raft_node_) {
            // 单机模式在同一次 Redis 执行中写分数、幂等键和事件，响应以该次执行结果为准。
            const auto written =
                redis_lb_->submit_once(user_id, display_name, score, idempotency_key, keep_highest,
                                       event_store_ ? event_store_->key_prefix() : std::string{});
            if (!written) {
                return v2::service::wrap_typed_response_if_needed(
                    decoded->typed_request,
                    make_error(static_cast<int>(v2::service::ServiceErrorCode::kStorageUnavailable),
                               "storage_unavailable"),
                    v3::proto::EnvelopeMessageKind::kLeaderboardSubmitResponse);
            }
            nlohmann::json body{{"status", "ok"}, {"user_id", user_id}};
            if (written->rank)
                body["rank"] = *written->rank;
            if (written->duplicate)
                body["idempotent"] = true;
            return reply(std::move(body));
        }

        const bool replicated_settlement = raft_owns_leaderboard() && keep_highest;
        if (replicated_settlement && idempotency_key.empty())
            return make_error(-1004, "missing_settlement_id");

        std::unique_lock lock(idempotency_mutex_, std::defer_lock);
        if (!idempotency_key.empty() && !replicated_settlement) {
            lock.lock();
            if (applied_idempotency_keys_.contains(idempotency_key)) {
                nlohmann::json body{{"status", "ok"}, {"user_id", user_id}, {"idempotent", true}};
                if (auto current_rank = rank_of(user_id); current_rank.has_value())
                    body["rank"] = *current_rank;
                return reply(std::move(body));
            }
        }

        if (raft_node_) {
            if (!raft_node_->is_leader()) {
                auto resp = make_error(-1003, "not_raft_leader:" + get_leader_hint());
                return v2::service::wrap_typed_response_if_needed(
                    decoded->typed_request, std::move(resp),
                    v3::proto::EnvelopeMessageKind::kLeaderboardSubmitResponse);
            }
            if (replicated_settlement) {
                std::lock_guard state_lock(raft_settlement_mutex_);
                if (raft_settlements_.contains(idempotency_key)) {
                    nlohmann::json body{
                        {"status", "ok"}, {"user_id", user_id}, {"idempotent", true}};
                    if (const auto rank = rank_of(user_id))
                        body["rank"] = *rank;
                    return reply(std::move(body));
                }
            }
            // 追加命令会回调状态机，进入此处前须释放状态机使用的结算锁。
            if (!raft_node_->append_command(
                    make_submit_command(user_id, display_name, score,
                                        replicated_settlement ? idempotency_key : std::string{},
                                        raft_node_->active_writer_format()))) {
                auto resp = make_error(-1005, "raft_commit_failed");
                return v2::service::wrap_typed_response_if_needed(
                    decoded->typed_request, std::move(resp),
                    v3::proto::EnvelopeMessageKind::kLeaderboardSubmitResponse);
            }
        } else {
            if (const auto previous =
                    leaderboard_.submit(user_id, display_name, score, keep_highest))
                record_score_event(user_id, display_name, score, *previous);
        }

        if (lock.owns_lock())
            applied_idempotency_keys_.insert(idempotency_key);
        nlohmann::json body{{"status", "ok"}, {"user_id", user_id}};
        if (auto new_rank = rank_of(user_id); new_rank.has_value())
            body["rank"] = *new_rank;
        return reply(std::move(body));
    }

    v2::service::BackendEnvelope handle_top(const v2::service::BackendEnvelope& req) {
        auto decoded = v2::service::decode_handler_payload(req);
        if (!decoded.has_value() || !decoded->payload.is_object()) {
            return make_error(-1004, "invalid_json");
        }
        const auto& doc = decoded->payload;
        std::size_t k = doc.value("k", 10);
        if (k > 100)
            k = 100; // cap

        nlohmann::json arr = nlohmann::json::array();

        if (!raft_owns_leaderboard() && redis_lb_ && redis_lb_->available()) {
            auto entries = redis_lb_->top_k(k);
            if (entries.empty() && leaderboard_.size() > 0) {
                auto fallback_entries = leaderboard_.top_k(k);
                for (const auto& e : fallback_entries) {
                    arr.push_back({
                        {"rank", e.rank},
                        {"user_id", e.user_id},
                        {"display_name", e.display_name},
                        {"score", e.score},
                    });
                }
            } else {
                for (const auto& e : entries) {
                    arr.push_back({
                        {"rank", e.rank},
                        {"user_id", e.user_id},
                        {"display_name", e.display_name},
                        {"score", e.score},
                    });
                }
            }
        } else {
            auto entries = leaderboard_.top_k(k);
            for (const auto& e : entries) {
                arr.push_back({
                    {"rank", e.rank},
                    {"user_id", e.user_id},
                    {"display_name", e.display_name},
                    {"score", e.score},
                });
            }
        }
        auto body = nlohmann::json{{"status", "ok"}, {"entries", std::move(arr)}};
        auto resp = make_response(body);
        return v2::service::wrap_typed_response_if_needed(
            decoded->typed_request, std::move(resp),
            v3::proto::EnvelopeMessageKind::kLeaderboardTopResponse);
    }

    v2::service::BackendEnvelope handle_rank(const v2::service::BackendEnvelope& req) {
        auto decoded = v2::service::decode_handler_payload(req);
        if (!decoded.has_value() || !decoded->payload.is_object()) {
            return make_error(-1004, "invalid_json");
        }
        const auto& doc = decoded->payload;
        std::string user_id = doc.value("user_id", "");
        if (user_id.empty())
            return make_error(-1004, "empty_user_id");

        std::optional<v3::persistence::LeaderboardEntry> entry;

        if (!raft_owns_leaderboard() && redis_lb_ && redis_lb_->available()) {
            entry = redis_lb_->rank_of(user_id);
        }
        if (!entry.has_value()) {
            auto mem_entry = leaderboard_.rank_of(user_id);
            if (mem_entry.has_value()) {
                entry = v3::persistence::LeaderboardEntry{
                    .user_id = mem_entry->user_id,
                    .display_name = mem_entry->display_name,
                    .score = mem_entry->score,
                    .rank = mem_entry->rank,
                };
            }
        }

        if (!entry.has_value()) {
            return make_error(static_cast<std::int32_t>(v2::service::ServiceErrorCode::kRejected),
                              "user_not_found");
        }
        auto body = nlohmann::json{
            {"status", "ok"},
            {"user_id", entry->user_id},
            {"rank", entry->rank},
            {"score", entry->score},
        };
        auto resp = make_response(body);
        return v2::service::wrap_typed_response_if_needed(
            decoded->typed_request, std::move(resp),
            v3::proto::EnvelopeMessageKind::kLeaderboardRankResponse);
    }

    v2::service::BackendEnvelope handle_raft_request_vote(const v2::service::BackendEnvelope& req) {
        if (!raft_node_) {
            return make_error(-1003, "raft_not_initialized");
        }

        v3::cluster::RequestVoteArgs args;
        try {
            args = v3::cluster::parse_request_vote(req.payload);
        } catch (const std::exception&) {
            return make_error(-1004, "invalid_json");
        }

        auto reply = raft_node_->handle_request_vote(args);
        v2::service::BackendEnvelope resp;
        resp.kind = v2::service::MessageKind::kResponse;
        resp.payload = v3::cluster::serialize_request_vote_reply(
            reply, v3::cluster::detect_raft_wire_format(req.payload));
        return resp;
    }

    v2::service::BackendEnvelope
    handle_raft_append_entries(const v2::service::BackendEnvelope& req) {
        if (!raft_node_) {
            return make_error(-1003, "raft_not_initialized");
        }

        v3::cluster::AppendEntriesArgs args;
        try {
            args = v3::cluster::parse_append_entries(req.payload);
        } catch (const std::exception&) {
            return make_error(-1004, "invalid_json");
        }

        auto reply = raft_node_->handle_append_entries(args);
        v2::service::BackendEnvelope resp;
        resp.kind = v2::service::MessageKind::kResponse;
        resp.payload = v3::cluster::serialize_append_entries_reply(
            reply, v3::cluster::detect_raft_wire_format(req.payload));
        return resp;
    }

    v2::service::BackendEnvelope handle_raft_capabilities(const v2::service::BackendEnvelope& req) {
        if (!raft_node_) {
            return make_error(-1003, "raft_not_initialized");
        }
        try {
            const auto reply = raft_node_->handle_capability_request(
                v3::cluster::parse_raft_capability_request(req.payload));
            v2::service::BackendEnvelope resp;
            resp.kind = v2::service::MessageKind::kResponse;
            resp.payload = v3::cluster::serialize_raft_capability_reply(reply);
            return resp;
        } catch (const std::exception&) {
            return make_error(-1004, "invalid_raft_capability");
        }
    }

    void apply_submit(const std::string& user_id, const std::string& display_name,
                      std::int64_t score) {
        // 应用 Raft 已提交的日志条目时，先取写入前的分数。
        std::int64_t previous_score = 0;
        bool had_previous_score = false;
        if (!raft_owns_leaderboard() && redis_lb_ && redis_lb_->available()) {
            if (auto entry = redis_lb_->rank_of(user_id); entry.has_value()) {
                previous_score = entry->score;
                had_previous_score = true;
            }
        }
        if (!had_previous_score) {
            if (auto entry = leaderboard_.rank_of(user_id); entry.has_value()) {
                previous_score = entry->score;
            }
        }

        leaderboard_.submit(user_id, display_name, score);
        if (!raft_owns_leaderboard() && redis_lb_ && redis_lb_->available()) {
            redis_lb_->submit(user_id, display_name, score);
        }

        record_score_event(user_id, display_name, score, previous_score);
    }

    void record_score_event(const std::string& user_id, const std::string& display_name,
                            std::int64_t score, std::int64_t previous_score) {
        if (!event_store_)
            return;
        nlohmann::json payload{
            {"user_id", user_id},
            {"score", score},
            {"leaderboard_id", "global"},
            {"display_name", display_name},
            {"previous_score", previous_score},
        };
        v3::persistence::EventRecord event;
        event.event_type = "score_submitted";
        event.aggregate_id = "leaderboard:global";
        event.payload = payload.dump();
        try {
            std::lock_guard lock(event_store_mutex_);
            if (!event_store_->append(std::move(event)))
                SPDLOG_WARN("Leaderboard: score event write failed for {}", user_id);
        } catch (const std::exception& ex) {
            SPDLOG_WARN("Leaderboard: score event write failed for {}: {}", user_id, ex.what());
        }
    }

    std::optional<std::int64_t> rank_of(const std::string& user_id) const {
        if (!raft_owns_leaderboard() && redis_lb_ && redis_lb_->available()) {
            if (auto entry = redis_lb_->rank_of(user_id); entry.has_value()) {
                return entry->rank;
            }
        }
        if (auto entry = leaderboard_.rank_of(user_id); entry.has_value()) {
            return entry->rank;
        }
        return std::nullopt;
    }

    bool apply_raft_entry(const std::string& encoded) {
        const auto command = v3::cluster::parse_raft_command(encoded);
        if (command.kind == v3::cluster::RaftCommandKind::kLeaderboardSettle) {
            // 以已提交日志的顺序判定高分，并记下每个已处理键，包括分数未提高的结算。
            std::lock_guard lock(raft_settlement_mutex_);
            if (!raft_settlements_.contains(command.settlement_id)) {
                leaderboard_.submit(command.user_id, command.display_name, command.score, true);
                raft_settlements_.insert(command.settlement_id);
            }
            return true;
        }
        if (command.kind != v3::cluster::RaftCommandKind::kLeaderboardSubmit) {
            throw std::invalid_argument("matchmaking command routed to leaderboard state machine");
        }
        if (raft_owns_leaderboard()) {
            // 此模式以 Raft 日志重放为准，避免各副本并发改写同一个 Redis 榜单。
            leaderboard_.submit(command.user_id, command.display_name, command.score);
        } else {
            apply_submit(command.user_id, command.display_name, command.score);
        }
        return true;
    }
};

LeaderboardService::LeaderboardService(std::uint16_t port) : impl_(std::make_unique<Impl>(port)) {}
LeaderboardService::~LeaderboardService() = default;
void LeaderboardService::start() {
    impl_->start();
}
void LeaderboardService::stop() {
    impl_->stop();
}
std::uint16_t LeaderboardService::local_port() const {
    return impl_->local_port();
}

void LeaderboardService::set_redis_leaderboard(
    std::shared_ptr<v3::persistence::RedisLeaderboard> redis_lb) {
    impl_->set_redis_leaderboard(std::move(redis_lb));
}

void LeaderboardService::set_redis_event_store(
    std::shared_ptr<v3::persistence::RedisEventStore> event_store) {
    impl_->set_redis_event_store(std::move(event_store));
}

void LeaderboardService::set_raft_config(v3::cluster::RaftConfig config) {
    impl_->set_raft_config(std::move(config));
}

bool LeaderboardService::is_raft_leader() const {
    return impl_->is_raft_leader();
}

void LeaderboardService::set_tls_config(std::optional<v3::cluster::TlsSessionConfig> tls_config) {
    impl_->set_tls_config(std::move(tls_config));
}

} // namespace v2::leaderboard
