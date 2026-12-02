// 普通 Redis 命令共用连接生命周期，榜单写入在 Lua 中处理需要原子更新的键。
// v3.1.0: RedisClient implementation backed by hiredis.

#include "v3/persistence/redis_client.h"

#if __has_include(<hiredis/hiredis.h>)
#include <hiredis/hiredis.h>
#include <nlohmann/json.hpp>
#include <string_view>
#else
#include <hiredis.h>
#endif

#include <chrono>

namespace v3::persistence {

class RedisClient::Impl {
  public:
    explicit Impl(Config cfg) : config_(std::move(cfg)) {}

    ~Impl() {
        if (ctx_)
            redisFree(ctx_);
    }

    bool is_connected() const {
        return ctx_ != nullptr && ctx_->err == 0;
    }

    bool reconnect() {
        if (ctx_) {
            redisFree(ctx_);
            ctx_ = nullptr;
        }

        struct timeval tv {};
        tv.tv_sec = config_.timeout.count() / 1000;
        tv.tv_usec = (config_.timeout.count() % 1000) * 1000;

        ctx_ = redisConnectWithTimeout(config_.host.c_str(), config_.port, tv);
        if (!ctx_ || ctx_->err)
            return false;

        if (redisSetTimeout(ctx_, tv) != REDIS_OK)
            return false;

        if (!config_.password.empty()) {
            auto* reply =
                static_cast<redisReply*>(redisCommand(ctx_, "AUTH %s", config_.password.c_str()));
            if (!reply || reply->type == REDIS_REPLY_ERROR) {
                if (reply)
                    freeReplyObject(reply);
                redisFree(ctx_);
                ctx_ = nullptr;
                return false;
            }
            freeReplyObject(reply);
        }
        return true;
    }

    std::optional<std::string> get(const std::string& key) {
        if (!ensure_connected())
            return std::nullopt;
        auto* reply = cmd("GET %s", key.c_str());
        if (!reply || reply->type == REDIS_REPLY_NIL) {
            free_if(reply);
            return std::nullopt;
        }
        if (reply->type != REDIS_REPLY_STRING) {
            freeReplyObject(reply);
            return std::nullopt;
        }
        std::string result(reply->str, reply->len);
        freeReplyObject(reply);
        return result;
    }

    bool set(const std::string& key, const std::string& value) {
        if (!ensure_connected())
            return false;
        auto* reply = cmd("SET %s %b", key.c_str(), value.data(), value.size());
        bool ok = reply && reply->type == REDIS_REPLY_STATUS;
        free_if(reply);
        return ok;
    }

    bool del(const std::string& key) {
        if (!ensure_connected())
            return false;
        auto* reply = cmd("DEL %s", key.c_str());
        // DEL returns integer count; 0 = key didn't exist (not an error)
        bool ok = reply && reply->type == REDIS_REPLY_INTEGER;
        free_if(reply);
        return ok;
    }

    bool exists(const std::string& key) {
        if (!ensure_connected())
            return false;
        auto* reply = cmd("EXISTS %s", key.c_str());
        bool ok = reply && reply->type == REDIS_REPLY_INTEGER && reply->integer > 0;
        free_if(reply);
        return ok;
    }

    std::int64_t incr(const std::string& key) {
        if (!ensure_connected())
            return -1;
        auto* reply = cmd("INCR %s", key.c_str());
        if (!reply || reply->type != REDIS_REPLY_INTEGER) {
            free_if(reply);
            return -1;
        }
        std::int64_t val = reply->integer;
        freeReplyObject(reply);
        return val;
    }

    bool lpush(const std::string& key, const std::string& value) {
        if (!ensure_connected())
            return false;
        auto* reply = cmd("LPUSH %s %b", key.c_str(), value.data(), value.size());
        bool ok = reply && reply->type == REDIS_REPLY_INTEGER;
        free_if(reply);
        return ok;
    }

    std::vector<std::string> lrange(const std::string& key, std::int64_t start, std::int64_t stop) {
        std::vector<std::string> result;
        if (!ensure_connected())
            return result;
        auto* reply = cmd("LRANGE %s %lld %lld", key.c_str(), static_cast<long long>(start),
                          static_cast<long long>(stop));
        if (!reply || reply->type != REDIS_REPLY_ARRAY) {
            free_if(reply);
            return result;
        }
        for (std::size_t i = 0; i < reply->elements; ++i) {
            auto* elem = reply->element[i];
            if (elem->type == REDIS_REPLY_STRING)
                result.emplace_back(elem->str, elem->len);
        }
        freeReplyObject(reply);
        return result;
    }

    std::int64_t llen(const std::string& key) {
        if (!ensure_connected())
            return -1;
        auto* reply = cmd("LLEN %s", key.c_str());
        if (!reply || reply->type != REDIS_REPLY_INTEGER) {
            free_if(reply);
            return -1;
        }
        std::int64_t val = reply->integer;
        freeReplyObject(reply);
        return val;
    }

    bool hset(const std::string& key, const std::string& field, const std::string& value) {
        if (!ensure_connected())
            return false;
        auto* reply = cmd("HSET %s %s %s", key.c_str(), field.c_str(), value.c_str());
        bool ok = reply && reply->type == REDIS_REPLY_INTEGER;
        free_if(reply);
        return ok;
    }

    std::optional<std::string> hget(const std::string& key, const std::string& field) {
        if (!ensure_connected())
            return std::nullopt;
        auto* reply = cmd("HGET %s %s", key.c_str(), field.c_str());
        if (!reply || reply->type == REDIS_REPLY_NIL) {
            free_if(reply);
            return std::nullopt;
        }
        if (reply->type != REDIS_REPLY_STRING) {
            freeReplyObject(reply);
            return std::nullopt;
        }
        std::string result(reply->str, reply->len);
        freeReplyObject(reply);
        return result;
    }

    std::int64_t hlen(const std::string& key) {
        if (!ensure_connected())
            return -1;
        auto* reply = cmd("HLEN %s", key.c_str());
        const auto count = reply && reply->type == REDIS_REPLY_INTEGER ? reply->integer : -1;
        free_if(reply);
        return count;
    }

    std::optional<ScoreWrite> write_score(const std::string& key, const std::string& member,
                                          const std::string& display_name, std::int64_t score,
                                          const std::string& settlement_id, bool keep_highest,
                                          const std::string& event_prefix) {
        if (!ensure_connected())
            return std::nullopt;
        // 先检查键类型，再原子比较分数并记录结算，避免并发补交互相覆盖。
        static constexpr auto script = R"lua(
            local function has_type(key, expected)
                local actual = redis.call('TYPE', key).ok
                return actual == 'none' or actual == expected
            end
            if not has_type(KEYS[1], 'zset') or not has_type(KEYS[2], 'hash')
                or not has_type(KEYS[3], 'hash') then
                return redis.error_reply('unexpected leaderboard key type')
            end
            local duplicate = ARGV[4] ~= '' and redis.call('HEXISTS', KEYS[3], ARGV[4]) == 1
            local updated = false
            if not duplicate then
                local current = redis.call('ZSCORE', KEYS[1], ARGV[1])
                updated = ARGV[5] ~= '1' or not current or tonumber(ARGV[3]) > tonumber(current)
                if updated then
                    if KEYS[4] then
                        -- Lua 运行错误不会回滚已执行的命令，所有类型和序列校验都放在写入前。
                        if not has_type(KEYS[4], 'string') or not has_type(KEYS[5], 'list')
                            or not has_type(KEYS[6], 'list') then
                            return redis.error_reply('unexpected leaderboard event key type')
                        end
                        local previous = tonumber(current or '0')
                        if not previous or previous == math.huge or previous == -math.huge then
                            return redis.error_reply('invalid previous leaderboard score')
                        end
                        local seq = redis.pcall('INCR', KEYS[4])
                        if type(seq) == 'table' then return seq end
                        local event = ARGV[6] .. [[,\"previous_score\":]]
                            .. string.format('%.0f', previous) .. '}","seq":'
                            .. redis.call('GET', KEYS[4]) .. '}'
                        redis.call('LPUSH', KEYS[5], event)
                        redis.call('LPUSH', KEYS[6], event)
                    end
                    redis.call('ZADD', KEYS[1], ARGV[3], ARGV[1])
                    if ARGV[2] ~= '' then redis.call('HSET', KEYS[2], ARGV[1], ARGV[2]) end
                end
                -- 较低分也必须标记为已处理，避免榜单后来降低时重复结算。
                if ARGV[4] ~= '' then redis.call('HSET', KEYS[3], ARGV[4], 1) end
            end
            local rank = redis.call('ZREVRANK', KEYS[1], ARGV[1])
            return {duplicate and 1 or 0, rank or -1, updated and 1 or 0}
        )lua";
        const auto names = key + ":names";
        const auto settlements = key + ":settlements";
        const auto score_text = std::to_string(score);
        const auto seq_key = event_prefix + ":next_seq";
        const auto aggregate_key = event_prefix + ":leaderboard:global";
        const auto type_key = event_prefix + ":by_type:score_submitted";
        const bool write_event = !event_prefix.empty();
        std::string event_json;
        if (write_event) {
            const auto timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(
                                       std::chrono::system_clock::now().time_since_epoch())
                                       .count();
            event_json = nlohmann::json{
                {"type", "score_submitted"},
                {"aggregate_id", "leaderboard:global"},
                {"ts", timestamp},
                {"trace_id",
                 0}}.dump();
            auto payload = nlohmann::json{
                {"user_id", member},
                {"display_name", display_name},
                {"leaderboard_id", "global"},
                {"score",
                 score}}.dump();
            // 事件的 payload 是内层 JSON 字符串。C++ 先完成转义，
            // Lua 再用同一次执行中读出的旧分数和生成的序号补齐事件 JSON。
            event_json.pop_back();
            payload.pop_back();
            event_json += ",\"payload\":" + nlohmann::json(payload).dump();
            event_json.pop_back();
        }
        // 事件索引与榜单和幂等键使用同一个 Redis 实例，由脚本一次处理。
        std::vector<std::string_view> args{"EVAL", script, write_event ? "6" : "3",
                                           key,    names,  settlements};
        if (write_event) {
            args.insert(args.end(), {seq_key, aggregate_key, type_key});
        }
        args.insert(args.end(), {member, display_name, score_text, settlement_id,
                                 keep_highest ? "1" : "0", event_json});
        std::vector<const char*> argv;
        std::vector<std::size_t> lengths;
        for (const auto arg : args) {
            argv.push_back(arg.data());
            lengths.push_back(arg.size());
        }
        auto* reply = static_cast<redisReply*>(
            redisCommandArgv(ctx_, static_cast<int>(argv.size()), argv.data(), lengths.data()));
        std::optional<ScoreWrite> result;
        if (reply && reply->type == REDIS_REPLY_ARRAY && reply->elements == 3 &&
            reply->element[0]->type == REDIS_REPLY_INTEGER &&
            reply->element[1]->type == REDIS_REPLY_INTEGER &&
            reply->element[2]->type == REDIS_REPLY_INTEGER) {
            const auto rank = reply->element[1]->integer;
            result = ScoreWrite{
                .rank = rank < 0 ? std::nullopt : std::optional<std::int64_t>(rank + 1),
                .duplicate = reply->element[0]->integer != 0,
                .updated = reply->element[2]->integer != 0,
            };
        }
        free_if(reply);
        return result;
    }

    bool zadd(const std::string& key, double score, const std::string& member) {
        if (!ensure_connected())
            return false;
        auto* reply = cmd("ZADD %s %f %s", key.c_str(), score, member.c_str());
        bool ok = reply && reply->type == REDIS_REPLY_INTEGER;
        free_if(reply);
        return ok;
    }

    std::vector<std::pair<std::string, double>>
    zrange_with_scores(const std::string& key, std::int64_t start, std::int64_t stop) {
        std::vector<std::pair<std::string, double>> result;
        if (!ensure_connected())
            return result;
        auto* reply = cmd("ZRANGE %s %lld %lld WITHSCORES", key.c_str(),
                          static_cast<long long>(start), static_cast<long long>(stop));
        if (!reply || reply->type != REDIS_REPLY_ARRAY) {
            free_if(reply);
            return result;
        }
        // Elements come in pairs: member, score, member, score...
        for (std::size_t i = 0; i + 1 < reply->elements; i += 2) {
            std::string member(reply->element[i]->str, reply->element[i]->len);
            double score = std::strtod(reply->element[i + 1]->str, nullptr);
            result.emplace_back(std::move(member), score);
        }
        freeReplyObject(reply);
        return result;
    }

    std::int64_t zcard(const std::string& key) {
        if (!ensure_connected())
            return -1;
        auto* reply = cmd("ZCARD %s", key.c_str());
        if (!reply || reply->type != REDIS_REPLY_INTEGER) {
            free_if(reply);
            return -1;
        }
        std::int64_t val = reply->integer;
        freeReplyObject(reply);
        return val;
    }

    std::vector<std::pair<std::string, double>>
    zrevrange_with_scores(const std::string& key, std::int64_t start, std::int64_t stop) {
        std::vector<std::pair<std::string, double>> result;
        if (!ensure_connected())
            return result;
        auto* reply = cmd("ZREVRANGE %s %lld %lld WITHSCORES", key.c_str(),
                          static_cast<long long>(start), static_cast<long long>(stop));
        if (!reply || reply->type != REDIS_REPLY_ARRAY) {
            free_if(reply);
            return result;
        }
        for (std::size_t i = 0; i + 1 < reply->elements; i += 2) {
            std::string member(reply->element[i]->str, reply->element[i]->len);
            double score = std::strtod(reply->element[i + 1]->str, nullptr);
            result.emplace_back(std::move(member), score);
        }
        freeReplyObject(reply);
        return result;
    }

    std::optional<std::int64_t> zrevrank(const std::string& key, const std::string& member) {
        if (!ensure_connected())
            return std::nullopt;
        auto* reply = cmd("ZREVRANK %s %s", key.c_str(), member.c_str());
        if (!reply || reply->type != REDIS_REPLY_INTEGER) {
            free_if(reply);
            return std::nullopt;
        }
        std::int64_t rank = reply->integer;
        freeReplyObject(reply);
        return rank;
    }

    std::optional<double> zscore(const std::string& key, const std::string& member) {
        if (!ensure_connected())
            return std::nullopt;
        auto* reply = cmd("ZSCORE %s %s", key.c_str(), member.c_str());
        if (!reply || reply->type == REDIS_REPLY_NIL) {
            free_if(reply);
            return std::nullopt;
        }
        if (reply->type != REDIS_REPLY_STRING) {
            freeReplyObject(reply);
            return std::nullopt;
        }
        double score = std::strtod(reply->str, nullptr);
        freeReplyObject(reply);
        return score;
    }

  private:
    bool ensure_connected() {
        if (is_connected())
            return true;
        return reconnect();
    }

    redisReply* cmd(const char* format, ...) {
        va_list ap;
        va_start(ap, format);
        auto* reply = static_cast<redisReply*>(redisvCommand(ctx_, format, ap));
        va_end(ap);
        return reply;
    }

    static void free_if(redisReply* reply) {
        if (reply)
            freeReplyObject(reply);
    }

    Config config_;
    redisContext* ctx_ = nullptr;
};

// ── PIMPL forwarding ──────────────────────────────────────────────────────

RedisClient::RedisClient(Config config) : impl_(std::make_unique<Impl>(std::move(config))) {}

RedisClient::~RedisClient() = default;

RedisClient::RedisClient(RedisClient&&) noexcept = default;
RedisClient& RedisClient::operator=(RedisClient&&) noexcept = default;

bool RedisClient::is_connected() const {
    return impl_->is_connected();
}
bool RedisClient::reconnect() {
    return impl_->reconnect();
}

std::optional<std::string> RedisClient::get(const std::string& key) {
    return impl_->get(key);
}

bool RedisClient::set(const std::string& key, const std::string& value) {
    return impl_->set(key, value);
}

bool RedisClient::del(const std::string& key) {
    return impl_->del(key);
}
bool RedisClient::exists(const std::string& key) {
    return impl_->exists(key);
}
std::int64_t RedisClient::incr(const std::string& key) {
    return impl_->incr(key);
}

bool RedisClient::lpush(const std::string& key, const std::string& value) {
    return impl_->lpush(key, value);
}

std::vector<std::string> RedisClient::lrange(const std::string& key, std::int64_t start,
                                             std::int64_t stop) {
    return impl_->lrange(key, start, stop);
}

std::int64_t RedisClient::llen(const std::string& key) {
    return impl_->llen(key);
}

std::optional<RedisClient::ScoreWrite>
RedisClient::write_score(const std::string& key, const std::string& member,
                         const std::string& display_name, std::int64_t score,
                         const std::string& settlement_id, bool keep_highest,
                         const std::string& event_prefix) {
    return impl_->write_score(key, member, display_name, score, settlement_id, keep_highest,
                              event_prefix);
}

bool RedisClient::zadd(const std::string& key, double score, const std::string& member) {
    return impl_->zadd(key, score, member);
}

std::vector<std::pair<std::string, double>>
RedisClient::zrange_with_scores(const std::string& key, std::int64_t start, std::int64_t stop) {
    return impl_->zrange_with_scores(key, start, stop);
}

std::int64_t RedisClient::zcard(const std::string& key) {
    return impl_->zcard(key);
}

bool RedisClient::hset(const std::string& key, const std::string& field, const std::string& value) {
    return impl_->hset(key, field, value);
}

std::optional<std::string> RedisClient::hget(const std::string& key, const std::string& field) {
    return impl_->hget(key, field);
}

std::int64_t RedisClient::hlen(const std::string& key) {
    return impl_->hlen(key);
}

std::vector<std::pair<std::string, double>>
RedisClient::zrevrange_with_scores(const std::string& key, std::int64_t start, std::int64_t stop) {
    return impl_->zrevrange_with_scores(key, start, stop);
}

std::optional<std::int64_t> RedisClient::zrevrank(const std::string& key,
                                                  const std::string& member) {
    return impl_->zrevrank(key, member);
}

std::optional<double> RedisClient::zscore(const std::string& key, const std::string& member) {
    return impl_->zscore(key, member);
}

} // namespace v3::persistence
