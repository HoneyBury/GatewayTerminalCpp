// 网关工作线程推进结算批次及游标，后台线程只投递当前批次并归档永久拒绝。
#include "v2/gateway/gateway_runtime.h"

#include <boost/asio/post.hpp>
#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <utility>

namespace v2::gateway {

void Runtime::submit_battle_finished_push_to_leaderboard(const nlohmann::json& push,
                                                         const std::string& room_id) {
    if (!push.is_object() || push.value("kind", "") != "battle_finished") {
        return;
    }
    if (!push.contains("scores") || !push["scores"].is_array()) {
        return;
    }

    std::vector<v2::battle::BattleScore> scores;
    scores.reserve(push["scores"].size());
    for (const auto& score : push["scores"]) {
        const auto user_id = score.value("user_id", std::string{});
        if (user_id.empty()) {
            continue;
        }
        scores.push_back(v2::battle::BattleScore{
            .user_id = user_id,
            .score = score.value("score", std::int64_t{0}),
        });
    }

    submit_battle_settlement_to_leaderboard(push.value("battle_id", std::string{}), room_id,
                                            push.value("reason", std::string{"finished"}), scores);
}

namespace {

std::uint64_t settlement_time_ms() {
    const auto elapsed = std::chrono::system_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
}

} // namespace

void Runtime::submit_battle_settlement_to_leaderboard(
    const std::string& battle_id, const std::string& room_id, const std::string& reason,
    const std::vector<v2::battle::BattleScore>& scores) {
    if (battle_id.empty() || !bridge_) {
        return;
    }

    LeaderboardSettlementBatch batch;
    std::unordered_set<std::string> batch_keys;
    for (const auto& score : scores) {
        if (score.user_id.empty()) {
            continue;
        }
        // 对局编号可能在进程间复用。新批次使用本进程的随机命名空间，磁盘重放沿用原键。
        if (settlement_namespace_.empty())
            settlement_namespace_ = boost::uuids::to_string(boost::uuids::random_generator()());
        const auto idempotency_key = settlement_namespace_ + ":" + battle_id + ":" + score.user_id;
        if (pending_leaderboard_settlement_keys_.contains(idempotency_key) ||
            !batch_keys.insert(idempotency_key).second) {
            continue;
        }

        nlohmann::json payload{
            {"user_id", score.user_id},
            {"display_name", score.user_id},
            {"score", score.score},
            {"idempotency_key", idempotency_key},
            {"source", "battle_settlement"},
            {"battle_id", battle_id},
            {"room_id", room_id},
            {"reason", reason},
        };

        batch.scores.push_back(
            {.key = idempotency_key, .user_id = score.user_id, .payload = payload.dump()});
    }
    if (batch.scores.empty())
        return;
    batch.enqueued_at_ms = settlement_time_ms();
    if (leaderboard_settlement_store_)
        batch.sequence = leaderboard_settlement_store_->append(batch);

    const bool send_now =
        pending_leaderboard_settlements_.empty() && !leaderboard_settlement_store_;
    // 启用持久化时，只有落盘成功才登记幂等键，写盘失败后可以用原键重试。
    pending_leaderboard_settlement_keys_.merge(batch_keys);
    pending_leaderboard_settlements_.push_back(std::move(batch));
    update_leaderboard_settlement_backlog();
    if (send_now)
        retry_leaderboard_settlement();
}

void Runtime::open_leaderboard_settlements(const std::filesystem::path& directory,
                                           LeaderboardSettlementLimits limits) {
    auto store = std::make_unique<LeaderboardSettlementStore>(directory, limits);
    // 从旧到新恢复批次，同时以磁盘中的幂等键重建去重状态。
    for (auto& batch : store->load()) {
        for (const auto& score : batch.scores)
            pending_leaderboard_settlement_keys_.insert(score.key);
        pending_leaderboard_settlements_.push_back(std::move(batch));
    }
    leaderboard_settlement_store_ = std::move(store);
    settlement_worker_ = std::make_unique<boost::asio::thread_pool>(1);
    update_leaderboard_settlement_backlog();
}

void Runtime::update_leaderboard_settlement_backlog() {
    // 运行时线程维护队列，HTTP 管理线程只读取受锁保护的统计快照。
    settlement_key_count_.store(pending_leaderboard_settlement_keys_.size(),
                                std::memory_order_relaxed);
    std::lock_guard lock(settlement_metrics_mutex_);
    settlement_metrics_.pending_batches = pending_leaderboard_settlements_.size();
    settlement_metrics_.pending_bytes =
        leaderboard_settlement_store_ ? leaderboard_settlement_store_->pending_bytes() : 0;
    oldest_settlement_enqueued_at_ms_ =
        pending_leaderboard_settlements_.empty()
            ? 0
            : pending_leaderboard_settlements_.front().enqueued_at_ms;
}

Runtime::SettlementMetrics Runtime::leaderboard_settlement_metrics() const {
    std::lock_guard lock(settlement_metrics_mutex_);
    auto metrics = settlement_metrics_;
    const auto now = settlement_time_ms();
    // 入队时间跨重启保存，系统时钟回拨时避免计算出负的等待时间。
    if (oldest_settlement_enqueued_at_ms_ > 0 && now > oldest_settlement_enqueued_at_ms_)
        metrics.oldest_age_ms = now - oldest_settlement_enqueued_at_ms_;
    return metrics;
}

std::optional<std::chrono::steady_clock::time_point> Runtime::next_leaderboard_retry() const {
    if (pending_leaderboard_settlements_.empty())
        return std::nullopt;
    return leaderboard_retry_at_;
}

void Runtime::stop_leaderboard_settlement_worker() {
    settlement_stop_.request_stop();
    if (settlement_worker_)
        settlement_worker_->join();
}

Runtime::SettlementDelivery
Runtime::deliver_leaderboard_batch(const LeaderboardSettlementBatch& batch,
                                   std::size_t next_score) {
    SettlementDelivery outcome{.next_score = next_score};
    const auto stop = settlement_stop_.get_token();
    while (!stop.stop_requested() && outcome.next_score < batch.scores.size()) {
        const auto& settlement = batch.scores[outcome.next_score];
        const auto result =
            bridge_->route(v2::service::ServiceId::kLeaderboard, "leaderboard_submit",
                           settlement.payload, settlement.user_id, stop);
        // 取消时 Redis 可能已提交。保留待补交记录，重启后由原幂等键处理不确定结果。
        if (stop.stop_requested())
            break;
        using v2::service::ServiceErrorCode;
        if (!result.success) {
            ++outcome.failures;
            const auto reason = backend_error_reason(result, v2::service::to_string(result.error));
            if (result.error == ServiceErrorCode::kTimeout ||
                result.error == ServiceErrorCode::kUnavailable ||
                result.error == ServiceErrorCode::kCircuitOpen ||
                result.error == ServiceErrorCode::kStorageUnavailable ||
                result.error == ServiceErrorCode::kInternalError ||
                reason.starts_with("not_raft_leader:")) {
                SPDLOG_DEBUG("Leaderboard settlement {} pending: {}", settlement.key, reason);
                break;
            }
            // 只有拒绝记录落盘后才能越过该条目。写入失败会保留整个待补交批次。
            if (batch.sequence != 0)
                leaderboard_settlement_store_->reject(settlement, reason);
            ++outcome.rejections;
            SPDLOG_ERROR("Leaderboard settlement {} rejected: {}", settlement.key, reason);
        }
        ++outcome.next_score;
    }
    return outcome;
}

void Runtime::retry_leaderboard_settlement() {
    using namespace std::chrono_literals;
    const auto ready_at = next_leaderboard_retry();
    const auto now = std::chrono::steady_clock::now();
    if (!bridge_ || !ready_at || *ready_at > now)
        return;

    const auto& batch = pending_leaderboard_settlements_.front();
    // 默认按秒退避。仅在后台请求进行中缩短等待，以便及时领取结果。
    leaderboard_retry_at_ = now + 1s;
    SettlementDelivery delivered{.next_score = next_settlement_score_};
    if (settlement_delivery_.valid()) {
        if (settlement_delivery_.wait_for(0ms) != std::future_status::ready) {
            leaderboard_retry_at_ = now + 10ms;
            return;
        }
        delivered = settlement_delivery_.get();
    } else if (next_settlement_score_ < batch.scores.size()) {
        if (settlement_worker_) {
            // 每次只投递一个批次。工作线程使用副本并持久化永久拒绝，网关线程推进游标。
            std::packaged_task<SettlementDelivery()> task(
                [this, batch, next_score = next_settlement_score_] {
                    return deliver_leaderboard_batch(batch, next_score);
                });
            auto result = task.get_future();
            boost::asio::post(*settlement_worker_, [task = std::move(task)]() mutable { task(); });
            settlement_delivery_ = std::move(result);
            leaderboard_retry_at_ = now + 10ms;
            return;
        }
        delivered = deliver_leaderboard_batch(batch, next_settlement_score_);
    }

    next_settlement_score_ = delivered.next_score;
    if (delivered.failures > 0) {
        std::lock_guard lock(settlement_metrics_mutex_);
        settlement_metrics_.delivery_failures += delivered.failures;
        settlement_metrics_.rejected_scores += delivered.rejections;
    }
    if (next_settlement_score_ < batch.scores.size())
        return;
    // 游标只保存在内存。全部条目处理后才删文件，途中重启会依靠幂等键重放整批。
    if (batch.sequence != 0)
        leaderboard_settlement_store_->complete(batch.sequence);
    // 在整批得到处理并清理磁盘记录后释放网关去重键，重放仍使用持久化的原键。
    for (const auto& score : batch.scores)
        pending_leaderboard_settlement_keys_.erase(score.key);
    pending_leaderboard_settlements_.pop_front();
    update_leaderboard_settlement_backlog();
    next_settlement_score_ = 0;
    leaderboard_retry_at_ = {};
}

} // namespace v2::gateway
