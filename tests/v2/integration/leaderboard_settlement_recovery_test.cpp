// 用实际 Redis 和已装配的子进程核对结算落盘、恢复、升级及回滚结果。
#include "gateway_process_test_fixture.h"

#include "boost_gateway/sdk/sdk_client.h"
#include "v2/auth/jwt_validator.h"
#include "v2/gateway/leaderboard_settlement_store.h"
#include "v2/service/backend_connection.h"
#include "v2/service/backend_server.h"
#include "v2/service/backend_service_error_codes.h"
#include "v3/persistence/redis_client.h"

#include <boost/asio.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <hiredis/hiredis.h>
#include <nlohmann/json.hpp>
#include <openssl/pem.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <map>
#include <optional>
#include <signal.h>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>

namespace {

constexpr auto kRedisHost = "127.0.0.1";
constexpr auto kLeaderboardKey = "gateway_test_leaderboard";
constexpr auto kLeaderboardEvents = "es:leaderboard:global";
constexpr auto kPendingMetric = "gateway_leaderboard_settlement_pending_batches";
constexpr auto kAgeMetric = "gateway_leaderboard_settlement_oldest_age_ms";
constexpr auto kFailureMetric = "gateway_leaderboard_settlement_delivery_failures_total";
namespace fs = std::filesystem;
constexpr auto kPlayer = "redis_recovery_player";
constexpr int kInitialScore = 420;
constexpr int kRecoveredScore = 840;
using boost_gateway::sdk::SdkClient;
using v3::persistence::RedisClient;

class ScopedEnvironmentOverride {
  public:
    ScopedEnvironmentOverride(const char* name, const std::string& value) : name_(name) {
        if (const auto* previous = std::getenv(name_)) {
            previous_ = previous;
        }
        if (::setenv(name_, value.c_str(), 1) != 0) {
            throw std::system_error(errno, std::generic_category(), name_);
        }
    }

    ScopedEnvironmentOverride(const ScopedEnvironmentOverride&) = delete;
    ScopedEnvironmentOverride& operator=(const ScopedEnvironmentOverride&) = delete;

    ~ScopedEnvironmentOverride() {
        if (previous_) {
            ::setenv(name_, previous_->c_str(), 1);
        } else {
            ::unsetenv(name_);
        }
    }

  private:
    const char* name_;
    std::optional<std::string> previous_;
};

class RedisRecoveryTest : public v2_test::MultiProcessFixture {
  protected:
    void SetUp() override {
        MultiProcessFixture::SetUp();
        redis_port_ = reserve_fixture_port();
        auto path = (std::filesystem::temp_directory_path() / "gateway-redis-XXXXXX").string();
        ASSERT_NE(::mkdtemp(path.data()), nullptr);
        test_dir_ = path;
        redis_dir_ = test_dir_ / "redis";
        std::filesystem::create_directory(redis_dir_);
    }

    void TearDown() override {
        MultiProcessFixture::TearDown();
        redis_.terminate();
        if (!test_dir_.empty()) {
            std::error_code error;
            std::filesystem::remove_all(test_dir_, error);
            EXPECT_FALSE(error) << error.message();
        }
    }

    void start_redis() {
        redis_ = v2_test::ProcessGuard(REDIS_SERVER_BINARY,
                                       {"--bind", kRedisHost, "--port", std::to_string(redis_port_),
                                        "--dir", redis_dir_.string(), "--save", "", "--appendonly",
                                        "yes", "--appendfsync", "always"});
        ASSERT_TRUE(redis_.started()) << redis_.startup_error();
        ASSERT_TRUE(wait_for_port(redis_port_));
        ASSERT_TRUE(redis_.is_running());
    }

    void expect_redis_score(int score) const {
        RedisClient redis({.host = kRedisHost, .port = redis_port_, .password = {}});
        ASSERT_TRUE(redis.reconnect());
        ASSERT_EQ(redis.zscore(kLeaderboardKey, kPlayer), score);
    }

    void check_battle_settlement_recovery(bool restart_gateway);
    void finish_battle(const std::string& name, std::string_view player_prefix = {}) const;
    void make_test_signer(std::string& public_key);
    std::string login_token(const std::string& user_id) const;
    std::map<std::string, std::uint64_t> settlement_metrics() const;

    std::filesystem::path test_dir_;
    std::filesystem::path redis_dir_;
    v2_test::ProcessGuard redis_;
    std::uint16_t redis_port_ = 0;
    std::optional<v2::auth::JwtValidator> signer_;
};

void RedisRecoveryTest::make_test_signer(std::string& public_key) {
    // 使用本次验收生成的 RS256 密钥，Login 只持有公钥，签名由测试客户端持有。
    const std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)> key_context(
        EVP_PKEY_CTX_new_id(EVP_PKEY_RSA, nullptr), EVP_PKEY_CTX_free);
    ASSERT_TRUE(key_context);
    ASSERT_EQ(EVP_PKEY_keygen_init(key_context.get()), 1);
    ASSERT_EQ(EVP_PKEY_CTX_set_rsa_keygen_bits(key_context.get(), 2048), 1);
    EVP_PKEY* generated = nullptr;
    ASSERT_EQ(EVP_PKEY_keygen(key_context.get(), &generated), 1);
    const std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key_pair(generated, EVP_PKEY_free);
    const std::unique_ptr<BIO, decltype(&BIO_free)> private_pem(BIO_new(BIO_s_mem()), BIO_free);
    const std::unique_ptr<BIO, decltype(&BIO_free)> public_pem(BIO_new(BIO_s_mem()), BIO_free);
    ASSERT_TRUE(private_pem);
    ASSERT_TRUE(public_pem);
    ASSERT_EQ(PEM_write_bio_PrivateKey(private_pem.get(), key_pair.get(), nullptr, nullptr, 0,
                                       nullptr, nullptr),
              1);
    ASSERT_EQ(PEM_write_bio_PUBKEY(public_pem.get(), key_pair.get()), 1);
    const auto pem_string = [](BIO* pem) {
        char* data = nullptr;
        const auto size = BIO_get_mem_data(pem, &data);
        return std::string(data, static_cast<std::size_t>(size));
    };
    public_key = pem_string(public_pem.get());
    signer_.emplace(v2::auth::JwtValidator::Config{.secret = {},
                                                   .public_key_pem = public_key,
                                                   .private_key_pem = pem_string(private_pem.get()),
                                                   .key_resolver = {},
                                                   .issuer = "gateway-rehearsal",
                                                   .audience = "gateway-sdk",
                                                   .require_expiration = true,
                                                   .signing_kid = {}});
}

std::string RedisRecoveryTest::login_token(const std::string& user_id) const {
    using namespace std::chrono;
    if (!signer_)
        return "token:" + user_id;
    const auto now = static_cast<std::uint64_t>(
        duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
    return signer_->generate({.sub = user_id,
                              .iss = "gateway-rehearsal",
                              .aud = "gateway-sdk",
                              .role = "player",
                              .display_name = user_id,
                              .iat = now,
                              .exp = now + 60,
                              .extra = {}});
}

void RedisRecoveryTest::finish_battle(const std::string& name,
                                      std::string_view player_prefix) const {
    const auto prefix = player_prefix.empty() ? name : std::string(player_prefix);
    const auto first_id = prefix + "_first";
    const auto second_id = prefix + "_second";
    SdkClient first;
    SdkClient second;
    ASSERT_TRUE(first.connect(kRedisHost, gateway_port_));
    ASSERT_TRUE(second.connect(kRedisHost, gateway_port_));
    ASSERT_TRUE(first.login(first_id, login_token(first_id)).ok);
    ASSERT_TRUE(second.login(second_id, login_token(second_id)).ok);
    ASSERT_TRUE(first.create_room(name).ok);
    ASSERT_TRUE(second.join_room(name).ok);
    ASSERT_TRUE(first.set_ready(true).ok);
    ASSERT_TRUE(second.set_ready(true).ok);
    ASSERT_TRUE(first.start_battle(name).ok);
    const auto finished = first.send_battle_input("finish:surrender");
    ASSERT_TRUE(finished.ok) << finished.error_message;
    EXPECT_NE(finished.error_message.find("battle_end_accepted:surrender"), std::string::npos);
}

std::map<std::string, std::uint64_t> RedisRecoveryTest::settlement_metrics() const {
    namespace asio = boost::asio;
    namespace beast = boost::beast;
    namespace http = beast::http;
    asio::io_context io;
    asio::ip::tcp::socket socket(io);
    socket.connect({asio::ip::address_v4::loopback(), gateway_http_port_});
    http::request<http::empty_body> request{http::verb::get, "/metrics", 11};
    request.set(http::field::host, kRedisHost);
    http::write(socket, request);
    beast::flat_buffer buffer;
    http::response<http::string_body> response;
    http::read(socket, buffer, response);
    EXPECT_EQ(response.result(), http::status::ok);
    std::map<std::string, std::uint64_t> metrics;
    std::istringstream lines(response.body());
    std::string line;
    while (std::getline(lines, line)) {
        std::istringstream item(line);
        std::string name;
        std::uint64_t value;
        if (item >> name >> value)
            metrics.emplace(std::move(name), value);
    }
    return metrics;
}

std::map<fs::path, std::string> pending_records(const fs::path& directory) {
    std::map<fs::path, std::string> records;
    for (const auto& entry : fs::directory_iterator(directory)) {
        if (entry.path().extension() != ".pending")
            continue;
        std::ifstream file(entry.path(), std::ios::binary);
        EXPECT_TRUE(file.is_open()) << entry.path();
        records.emplace(entry.path(), std::string(std::istreambuf_iterator<char>(file), {}));
    }
    return records;
}

struct RedisStorageSample {
    std::uint64_t used_memory_bytes;
    std::uint64_t aof_bytes;
};

std::optional<RedisStorageSample> sample_redis_storage(std::uint16_t port) {
    const timeval timeout{1, 0};
    const std::unique_ptr<redisContext, decltype(&redisFree)> connection(
        redisConnectWithTimeout(kRedisHost, port, timeout), redisFree);
    if (!connection || connection->err || redisSetTimeout(connection.get(), timeout) != REDIS_OK) {
        return std::nullopt;
    }
    const std::unique_ptr<redisReply, decltype(&freeReplyObject)> reply(
        static_cast<redisReply*>(redisCommand(connection.get(), "INFO")), freeReplyObject);
    if (!reply || reply->type != REDIS_REPLY_STRING) {
        return std::nullopt;
    }

    // INFO 的 AOF 字节数同时适用于单文件和多文件 AOF。
    const std::string_view info(reply->str, reply->len);
    const auto read_bytes = [info](std::string_view field) -> std::optional<std::uint64_t> {
        const auto start = info.find(field);
        if (start == std::string_view::npos) {
            return std::nullopt;
        }
        auto value = info.substr(start + field.size());
        value = value.substr(0, value.find('\r'));
        std::uint64_t bytes = 0;
        const auto end = value.data() + value.size();
        const auto parsed = std::from_chars(value.data(), end, bytes);
        if (parsed.ec != std::errc{} || parsed.ptr != end) {
            return std::nullopt;
        }
        return bytes;
    };
    const auto used_memory = read_bytes("\nused_memory:");
    const auto aof_size = read_bytes("\naof_current_size:");
    if (!used_memory || !aof_size) {
        return std::nullopt;
    }
    return RedisStorageSample{*used_memory, *aof_size};
}

void expect_rank(SdkClient& client, int score) {
    const auto result = client.leaderboard_rank(kPlayer);
    ASSERT_TRUE(result.ok) << result.error_message;
    const auto rank = nlohmann::json::parse(result.response_body, nullptr, false);
    ASSERT_TRUE(rank.is_object()) << result.response_body;
    EXPECT_EQ(rank.value("user_id", ""), kPlayer);
    EXPECT_EQ(rank.value("rank", 0), 1);
    EXPECT_EQ(rank.value("score", 0), score);
}

TEST_F(RedisRecoveryTest, LeaderboardRecoversPersistedScoresAfterRestarts) {
    const ScopedEnvironmentOverride host("REDIS_HOST", kRedisHost);
    const ScopedEnvironmentOverride port("REDIS_PORT", std::to_string(redis_port_));
    const ScopedEnvironmentOverride password("REDIS_PASSWORD", "");
    const ScopedEnvironmentOverride key("REDIS_LEADERBOARD_KEY", kLeaderboardKey);

    ASSERT_NO_FATAL_FAILURE(start_redis());
    ASSERT_TRUE(start_all(true)) << startup_error();

    SdkClient client;
    ASSERT_TRUE(client.connect(kRedisHost, gateway_port_));
    ASSERT_TRUE(client.login(kPlayer, std::string("token:") + kPlayer).ok);
    auto submit = client.leaderboard_submit(kPlayer, "Redis Recovery Player", kInitialScore);
    ASSERT_TRUE(submit.ok) << submit.error_message;
    ASSERT_NO_FATAL_FAILURE(expect_redis_score(kInitialScore));

    stop_service("leaderboard");
    ASSERT_EQ(find_service("leaderboard")->process.exit_code(), 0);
    ASSERT_TRUE(start_service("leaderboard")) << startup_error();
    ASSERT_NO_FATAL_FAILURE(expect_rank(client, kInitialScore));

    redis_.terminate();
    ASSERT_EQ(redis_.exit_code(), 0);
    EXPECT_FALSE(client.leaderboard_rank(kPlayer).ok);
    const auto unavailable = client.leaderboard_submit(kPlayer, "Redis Recovery Player", 1234);
    EXPECT_FALSE(unavailable.ok);
    EXPECT_EQ(unavailable.error_code,
              v2::service::to_client_error(v2::service::ServiceErrorCode::kStorageUnavailable));

    const auto settle = [&](const std::string& user, int score, const std::string& key) {
        v2::service::BackendConnection connection({.host = kRedisHost, .port = leaderboard_port_});
        if (!connection.connect())
            return std::optional<v2::service::BackendEnvelope>{};
        return connection.send_request({
            .target_service = v2::service::ServiceId::kLeaderboard,
            .kind = v2::service::MessageKind::kRequest,
            .payload = nlohmann::json{{"user_id", user},
                                      {"score", score},
                                      {"source", "battle_settlement"},
                                      {"idempotency_key", key}}
                           .dump(),
            .message_type = "leaderboard_submit",
        });
    };
    const auto failed_settlement = settle(kPlayer, kRecoveredScore, "battle:player");
    ASSERT_TRUE(failed_settlement);
    EXPECT_EQ(failed_settlement->error_code,
              static_cast<int>(v2::service::ServiceErrorCode::kStorageUnavailable));

    ASSERT_NO_FATAL_FAILURE(start_redis());
    ASSERT_NO_FATAL_FAILURE(expect_redis_score(kInitialScore));
    client.disconnect();
    ASSERT_TRUE(client.connect(kRedisHost, gateway_port_));
    const auto login = client.login(kPlayer, std::string("token:") + kPlayer);
    ASSERT_TRUE(login.ok) << login.error_message;
    ASSERT_EQ(login.user_id, kPlayer);
    ASSERT_NO_FATAL_FAILURE(expect_rank(client, kInitialScore));

    submit = client.leaderboard_submit(kPlayer, "Redis Recovery Player", kRecoveredScore);
    ASSERT_TRUE(submit.ok) << submit.error_message;
    ASSERT_NO_FATAL_FAILURE(expect_redis_score(kRecoveredScore));

    // 并发后端会话需要独立的 Redis 连接。
    auto another_player = std::async(std::launch::async, settle, "other_player", 1, "battle:other");
    const auto settled = settle(kPlayer, kRecoveredScore + 100, "newer-battle:player");
    const auto other_result = another_player.get();
    ASSERT_TRUE(settled);
    ASSERT_TRUE(other_result);
    EXPECT_EQ(settled->kind, v2::service::MessageKind::kResponse);
    EXPECT_EQ(other_result->kind, v2::service::MessageKind::kResponse);
    EXPECT_FALSE(nlohmann::json::parse(settled->payload).value("idempotent", false));

    // 模拟较早的一场对局迟到。它应结清幂等键，但保留新对局写入的较高分。
    RedisClient redis({.host = kRedisHost, .port = redis_port_, .password = {}});
    ASSERT_TRUE(redis.reconnect());
    const auto events = redis.llen(kLeaderboardEvents);
    const auto late = settle(kPlayer, kInitialScore, "older-battle:player");
    ASSERT_TRUE(late);
    ASSERT_EQ(late->kind, v2::service::MessageKind::kResponse);
    EXPECT_FALSE(nlohmann::json::parse(late->payload).value("idempotent", false));
    EXPECT_EQ(redis.llen(kLeaderboardEvents), events);
    ASSERT_NO_FATAL_FAILURE(expect_rank(client, kRecoveredScore + 100));

    ASSERT_TRUE(client.leaderboard_submit(kPlayer, "Redis Recovery Player", 100).ok);
    stop_service("leaderboard");
    ASSERT_TRUE(start_service("leaderboard")) << startup_error();
    const auto duplicate = settle(kPlayer, kInitialScore, "older-battle:player");
    ASSERT_TRUE(duplicate);
    ASSERT_EQ(duplicate->kind, v2::service::MessageKind::kResponse);
    EXPECT_TRUE(nlohmann::json::parse(duplicate->payload).value("idempotent", false));
    ASSERT_NO_FATAL_FAILURE(expect_rank(client, 100));
    EXPECT_EQ(redis.llen(kLeaderboardEvents), events + 1);
}

void RedisRecoveryTest::check_battle_settlement_recovery(bool restart_gateway) {
    using namespace std::chrono_literals;
    const ScopedEnvironmentOverride host("REDIS_HOST", kRedisHost);
    const ScopedEnvironmentOverride port("REDIS_PORT", std::to_string(redis_port_));
    const ScopedEnvironmentOverride password("REDIS_PASSWORD", "");
    const ScopedEnvironmentOverride key("REDIS_LEADERBOARD_KEY", kLeaderboardKey);
    const auto settlements = test_dir_ / "settlements";
    const ScopedEnvironmentOverride settlement_directory("GATEWAY_SETTLEMENT_DIR",
                                                         settlements.string());
    ASSERT_NO_FATAL_FAILURE(start_redis());
    ASSERT_TRUE(start_all(true)) << startup_error();

    SdkClient alice;
    SdkClient bob;
    ASSERT_TRUE(alice.connect(kRedisHost, gateway_port_));
    ASSERT_TRUE(bob.connect(kRedisHost, gateway_port_));
    ASSERT_TRUE(alice.login("settlement_alice", "token:alice").ok);
    ASSERT_TRUE(bob.login("settlement_bob", "token:bob").ok);
    ASSERT_TRUE(alice.create_room("settlement_retry_room").ok);
    ASSERT_TRUE(bob.join_room("settlement_retry_room").ok);
    ASSERT_TRUE(alice.set_ready(true).ok);
    ASSERT_TRUE(bob.set_ready(true).ok);
    ASSERT_TRUE(alice.start_battle("settlement_retry_room").ok);

    stop_service("leaderboard");
    ASSERT_EQ(find_service("leaderboard")->process.exit_code(), 0);
    const auto finished = alice.send_battle_input("finish:surrender");
    ASSERT_TRUE(finished.ok) << finished.error_message;
    ASSERT_NE(finished.error_message.find("battle_end_accepted:surrender"), std::string::npos);

    RedisClient redis({.host = kRedisHost, .port = redis_port_, .password = {}});
    ASSERT_TRUE(redis.reconnect());
    ASSERT_EQ(redis.zcard(kLeaderboardKey), 0);
    std::filesystem::path record;
    const auto replay = test_dir_ / "replay";
    if (restart_gateway) {
        for (const auto& entry : std::filesystem::directory_iterator(settlements)) {
            if (entry.path().extension() == ".pending") {
                ASSERT_TRUE(record.empty());
                record = entry.path();
            }
        }
        ASSERT_FALSE(record.empty()) << "Gateway acknowledged finish without a pending record";
        ASSERT_TRUE(std::filesystem::copy_file(record, replay));
        auto* gateway = find_service("gateway");
        ASSERT_NE(gateway, nullptr);
        gateway->process.kill();
        ASSERT_EQ(gateway->process.exit_code(), -SIGKILL);
        alice.disconnect();
        bob.disconnect();
        ASSERT_TRUE(start_service("gateway")) << startup_error();
        ASSERT_TRUE(std::filesystem::exists(record));
    }
    ASSERT_TRUE(start_service("leaderboard")) << startup_error();

    const auto deadline = std::chrono::steady_clock::now() + 12s;
    while (redis.llen("es:leaderboard:global") < 2 && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(100ms);
    ASSERT_EQ(redis.zcard(kLeaderboardKey), 2);
    EXPECT_EQ(redis.llen("es:leaderboard:global"), 2);
    EXPECT_TRUE(redis.zscore(kLeaderboardKey, "settlement_alice").has_value());
    EXPECT_TRUE(redis.zscore(kLeaderboardKey, "settlement_bob").has_value());
    if (restart_gateway) {
        const auto drained = std::chrono::steady_clock::now() + 5s;
        while (std::filesystem::exists(record) && std::chrono::steady_clock::now() < drained)
            std::this_thread::sleep_for(50ms);
        ASSERT_FALSE(std::filesystem::exists(record));

        // 恢复同一条记录，模拟 Redis 写入成功后、网关清理记录前崩溃。
        stop_service("gateway");
        ASSERT_TRUE(std::filesystem::copy_file(replay, record));
        ASSERT_TRUE(start_service("gateway")) << startup_error();
        const auto replayed = std::chrono::steady_clock::now() + 10s;
        while (std::filesystem::exists(record) && std::chrono::steady_clock::now() < replayed)
            std::this_thread::sleep_for(50ms);
        ASSERT_FALSE(std::filesystem::exists(record));
        EXPECT_EQ(redis.llen("es:leaderboard:global"), 2);
        ASSERT_TRUE(alice.connect(kRedisHost, gateway_port_));
        ASSERT_TRUE(alice.login("settlement_alice", "token:alice").ok);
    }
    EXPECT_TRUE(alice.leaderboard_rank("settlement_alice").ok);
    ASSERT_TRUE(alice.leaderboard_submit("settlement_alice", "Alice", 99).ok);
    EXPECT_FALSE(alice.send_battle_input("finish:surrender").ok);
    EXPECT_EQ(redis.zscore(kLeaderboardKey, "settlement_alice"), 99);
    EXPECT_EQ(redis.llen("es:leaderboard:global"), 3);
}

TEST_F(RedisRecoveryTest, BattleSettlementRetriesWhileLeaderboardIsOffline) {
    check_battle_settlement_recovery(false);
}

TEST_F(RedisRecoveryTest, BattleSettlementSurvivesGatewayCrash) {
    check_battle_settlement_recovery(true);
}

TEST_F(RedisRecoveryTest, RoomRestartKeepsBothBattleSettlements) {
    using namespace std::chrono_literals;
    const auto directory = test_dir_ / "settlements";
    const ScopedEnvironmentOverride host("REDIS_HOST", kRedisHost);
    const ScopedEnvironmentOverride port("REDIS_PORT", std::to_string(redis_port_));
    const ScopedEnvironmentOverride password("REDIS_PASSWORD", "");
    const ScopedEnvironmentOverride key("REDIS_LEADERBOARD_KEY", kLeaderboardKey);
    const ScopedEnvironmentOverride settlement_directory("GATEWAY_SETTLEMENT_DIR",
                                                         directory.string());
    ASSERT_NO_FATAL_FAILURE(start_redis());
    ASSERT_TRUE(start_all(true)) << startup_error();
    stop_service("leaderboard");

    ASSERT_NO_FATAL_FAILURE(finish_battle("before_room_restart"));
    stop_service("room");
    ASSERT_TRUE(start_service("room")) << startup_error();
    ASSERT_NO_FATAL_FAILURE(finish_battle("after_room_restart"));

    const auto records = pending_records(directory);
    ASSERT_EQ(records.size(), 2U);
    const auto first_battle = nlohmann::json::parse(records.begin()->second).at("scores").at(0);
    const auto second_battle = nlohmann::json::parse(records.rbegin()->second).at("scores").at(0);
    EXPECT_NE(first_battle.at("battle_id"), second_battle.at("battle_id"));

    ASSERT_TRUE(start_service("leaderboard")) << startup_error();
    RedisClient redis({.host = kRedisHost, .port = redis_port_, .password = {}});
    ASSERT_TRUE(redis.reconnect());
    const auto drain = [&] {
        const auto deadline = std::chrono::steady_clock::now() + 10s;
        while (!pending_records(directory).empty() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(50ms);
        ASSERT_TRUE(pending_records(directory).empty());
    };
    ASSERT_NO_FATAL_FAILURE(drain());
    ASSERT_EQ(redis.zcard(kLeaderboardKey), 4);
    ASSERT_EQ(redis.llen(kLeaderboardEvents), 4);

    // 模拟两条已提交记录在清理前随 Gateway 崩溃留下，验证重放仍使用原键。
    stop_service("gateway");
    for (const auto& [path, record] : records) {
        std::ofstream file(path);
        ASSERT_TRUE(file << record);
    }
    ASSERT_TRUE(start_service("gateway")) << startup_error();
    ASSERT_NO_FATAL_FAILURE(drain());
    EXPECT_EQ(redis.zcard(kLeaderboardKey), 4);
    EXPECT_EQ(redis.llen(kLeaderboardEvents), 4);
}

TEST_F(RedisRecoveryTest, TcpQueueRejectsOversizedBusinessBodyAndKeepsSessionUsable) {
    const ScopedEnvironmentOverride limit("GATEWAY_TCP_QUEUE_MAX_BODY_BYTES", "128");
    gateway_http_port_ = reserve_fixture_port();
    ASSERT_TRUE(start_all(true)) << startup_error();
    SdkClient client;
    ASSERT_TRUE(client.connect(kRedisHost, gateway_port_));
    const auto refused = client.login("queue_player", "token:" + std::string(256, 'a'));
    EXPECT_FALSE(refused.ok);
    EXPECT_EQ(refused.error_message, "gateway_queue_overloaded");
    EXPECT_TRUE(client.echo(std::string(256, 'e')).ok);
    EXPECT_TRUE(client.login("queue_player", "token:queue_player").ok);
    EXPECT_EQ(settlement_metrics().at("gateway_runtime_queue_rejected_packets_total"), 1);
}

TEST_F(RedisRecoveryTest, FullSettlementBacklogPreservesAcceptedScoresAndAllowsRetry) {
    using namespace std::chrono_literals;
    const auto directory = test_dir_ / "settlements";
    const ScopedEnvironmentOverride host("REDIS_HOST", kRedisHost);
    const ScopedEnvironmentOverride port("REDIS_PORT", std::to_string(redis_port_));
    const ScopedEnvironmentOverride key("REDIS_LEADERBOARD_KEY", kLeaderboardKey);
    const ScopedEnvironmentOverride settlement_directory("GATEWAY_SETTLEMENT_DIR",
                                                         directory.string());
    const ScopedEnvironmentOverride batches("GATEWAY_SETTLEMENT_MAX_BATCHES", "1");
    gateway_http_port_ = reserve_fixture_port();
    ASSERT_NO_FATAL_FAILURE(start_redis());
    ASSERT_TRUE(start_all(true)) << startup_error();
    stop_service("leaderboard");
    ASSERT_NO_FATAL_FAILURE(finish_battle("backlog_first"));
    const auto before = pending_records(directory);
    ASSERT_EQ(before.size(), 1U);
    EXPECT_EQ(settlement_metrics().at("gateway_leaderboard_settlement_pending_bytes"),
              before.begin()->second.size());

    SdkClient alice;
    SdkClient bob;
    ASSERT_TRUE(alice.connect(kRedisHost, gateway_port_));
    ASSERT_TRUE(bob.connect(kRedisHost, gateway_port_));
    ASSERT_TRUE(alice.login("backlog_alice", "token:alice").ok);
    ASSERT_TRUE(bob.login("backlog_bob", "token:bob").ok);
    ASSERT_TRUE(alice.create_room("backlog_second").ok);
    ASSERT_TRUE(bob.join_room("backlog_second").ok);
    ASSERT_TRUE(alice.set_ready(true).ok);
    ASSERT_TRUE(bob.set_ready(true).ok);
    ASSERT_TRUE(alice.start_battle("backlog_second").ok);
    const auto refused = alice.send_battle_input("finish:surrender");
    EXPECT_FALSE(refused.ok);
    EXPECT_EQ(refused.error_message, "leaderboard_settlement_backlog_full");
    EXPECT_EQ(pending_records(directory), before);
    EXPECT_EQ(settlement_metrics().at("gateway_leaderboard_settlement_backlog_refusals_total"), 1);

    ASSERT_TRUE(start_service("leaderboard")) << startup_error();
    const auto drain = [&] {
        const auto deadline = std::chrono::steady_clock::now() + 10s;
        while (!pending_records(directory).empty() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(50ms);
        ASSERT_TRUE(pending_records(directory).empty());
    };
    ASSERT_NO_FATAL_FAILURE(drain());
    const auto retried = alice.send_battle_input("finish:surrender");
    ASSERT_TRUE(retried.ok) << retried.error_message;
    ASSERT_NO_FATAL_FAILURE(drain());
    RedisClient redis({.host = kRedisHost, .port = redis_port_, .password = {}});
    ASSERT_TRUE(redis.reconnect());
    EXPECT_EQ(redis.zcard(kLeaderboardKey), 4);
    EXPECT_EQ(redis.llen(kLeaderboardEvents), 4);
    EXPECT_EQ(settlement_metrics().at("gateway_leaderboard_settlement_pending_bytes"), 0);
}

TEST_F(RedisRecoveryTest, SettlementBacklogMetricsDuringLeaderboardOutage) {
    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;
    const ScopedEnvironmentOverride host("REDIS_HOST", kRedisHost);
    const ScopedEnvironmentOverride port("REDIS_PORT", std::to_string(redis_port_));
    const ScopedEnvironmentOverride password("REDIS_PASSWORD", "");
    const ScopedEnvironmentOverride key("REDIS_LEADERBOARD_KEY", kLeaderboardKey);
    const auto settlements = test_dir_ / "settlements";
    const ScopedEnvironmentOverride settlement_directory("GATEWAY_SETTLEMENT_DIR",
                                                         settlements.string());
    // 演练集中使用回环地址，放宽登录限流以单独测量排行榜故障对延迟的影响。
    const ScopedEnvironmentOverride login_limit("V2_RATE_LIMIT_LOGIN", "1000");
    gateway_http_port_ = reserve_fixture_port();
    ASSERT_NO_FATAL_FAILURE(start_redis());
    ASSERT_TRUE(start_all(true)) << startup_error();
    ASSERT_TRUE(wait_for_port(gateway_http_port_));
    EXPECT_EQ(settlement_metrics().at(kPendingMetric), 0);

    const auto probe = [&](const std::string& user, auto& login_max, auto& room_max) {
        SdkClient client;
        ASSERT_TRUE(client.connect(kRedisHost, gateway_port_));
        auto start = Clock::now();
        const auto login = client.login(user, "token:" + user);
        ASSERT_TRUE(login.ok) << login.error_message;
        login_max = std::max(login_max, Clock::now() - start);
        start = Clock::now();
        ASSERT_TRUE(client.create_room(user).ok);
        room_max = std::max(room_max, Clock::now() - start);
    };
    Clock::duration healthy_login_max{}, healthy_room_max{}, outage_login_max{}, outage_room_max{};
    constexpr int batches = 8;
    for (int i = 0; i < batches; ++i) {
        ASSERT_NO_FATAL_FAILURE(
            probe("healthy_" + std::to_string(i), healthy_login_max, healthy_room_max));
    }

    stop_service("leaderboard");
    for (int i = 0; i < batches; ++i) {
        ASSERT_NO_FATAL_FAILURE(finish_battle("outage_" + std::to_string(i)));
        ASSERT_NO_FATAL_FAILURE(
            probe("probe_" + std::to_string(i), outage_login_max, outage_room_max));
        std::this_thread::sleep_for(300ms);
    }
    const auto offline = settlement_metrics();
    EXPECT_EQ(offline.at(kPendingMetric), batches);
    EXPECT_GE(offline.at(kAgeMetric), 2000);
    EXPECT_GT(offline.at(kFailureMetric), 0);
    EXPECT_EQ(pending_records(settlements).size(), batches);

    const auto restored_at = Clock::now();
    ASSERT_TRUE(start_service("leaderboard")) << startup_error();
    auto recovered = settlement_metrics();
    // 后端连续失败会触发 30 秒熔断。保留生产默认值，验证半开后自动补交。
    const auto deadline = restored_at + 40s;
    while (recovered.at(kPendingMetric) > 0 && Clock::now() < deadline) {
        std::this_thread::sleep_for(50ms);
        recovered = settlement_metrics();
    }
    EXPECT_EQ(recovered.at(kPendingMetric), 0);
    EXPECT_EQ(recovered.at(kAgeMetric), 0);
    EXPECT_GE(recovered.at(kFailureMetric), offline.at(kFailureMetric));
    const auto micros = [](auto duration) {
        return std::chrono::duration_cast<std::chrono::microseconds>(duration).count();
    };
    std::cout << "settlement outage batches=" << batches << " oldest_ms=" << offline.at(kAgeMetric)
              << " failed_attempts=" << offline.at(kFailureMetric)
              << " recover_us=" << micros(Clock::now() - restored_at)
              << " healthy_login_max_us=" << micros(healthy_login_max)
              << " healthy_room_max_us=" << micros(healthy_room_max)
              << " outage_login_max_us=" << micros(outage_login_max)
              << " outage_room_max_us=" << micros(outage_room_max) << '\n';

    RedisClient redis({.host = kRedisHost, .port = redis_port_, .password = {}});
    ASSERT_TRUE(redis.reconnect());
    EXPECT_EQ(redis.zcard(kLeaderboardKey), batches * 2);
    EXPECT_EQ(redis.llen(kLeaderboardEvents), batches * 2);
    EXPECT_TRUE(pending_records(settlements).empty());
}

TEST_F(RedisRecoveryTest, SettlementRetriesWhenEventStorageRejectsWrite) {
    using namespace std::chrono_literals;
    const ScopedEnvironmentOverride host("REDIS_HOST", kRedisHost);
    const ScopedEnvironmentOverride port("REDIS_PORT", std::to_string(redis_port_));
    const ScopedEnvironmentOverride password("REDIS_PASSWORD", "");
    const ScopedEnvironmentOverride key("REDIS_LEADERBOARD_KEY", kLeaderboardKey);
    const auto settlements = test_dir_ / "settlements";
    const ScopedEnvironmentOverride directory("GATEWAY_SETTLEMENT_DIR", settlements.string());
    gateway_http_port_ = reserve_fixture_port();
    ASSERT_NO_FATAL_FAILURE(start_redis());
    ASSERT_TRUE(start_all(true)) << startup_error();
    ASSERT_TRUE(wait_for_port(gateway_http_port_));
    RedisClient redis({.host = kRedisHost, .port = redis_port_, .password = {}});
    constexpr auto type_key = "es:by_type:score_submitted";
    // 损坏事件索引后，分数和幂等键都应等待同一笔写入重试。
    ASSERT_TRUE(redis.set(type_key, "wrong-type"));
    ASSERT_NO_FATAL_FAILURE(finish_battle("atomic_event"));
    const auto failure_deadline = std::chrono::steady_clock::now() + 5s;
    while (settlement_metrics().at(kFailureMetric) == 0 &&
           std::chrono::steady_clock::now() < failure_deadline)
        std::this_thread::sleep_for(50ms);
    ASSERT_GT(settlement_metrics().at(kFailureMetric), 0U);
    EXPECT_EQ(redis.zcard(kLeaderboardKey), 0);
    EXPECT_EQ(redis.llen(kLeaderboardEvents), 0);
    EXPECT_EQ(pending_records(settlements).size(), 1U);
    ASSERT_TRUE(redis.del(type_key));
    const auto recovery_deadline = std::chrono::steady_clock::now() + 5s;
    while (settlement_metrics().at(kPendingMetric) != 0 &&
           std::chrono::steady_clock::now() < recovery_deadline)
        std::this_thread::sleep_for(50ms);
    EXPECT_TRUE(pending_records(settlements).empty());
    EXPECT_EQ(redis.zcard(kLeaderboardKey), 2);
    EXPECT_EQ(redis.llen(kLeaderboardEvents), 2);
    EXPECT_EQ(redis.lrange(kLeaderboardEvents, 0, -1), redis.lrange(type_key, 0, -1));
}

TEST_F(RedisRecoveryTest, SlowLeaderboardDoesNotBlockLoginRoomOrBattle) {
    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;
    using Latencies = std::vector<Clock::duration>;
    constexpr auto queue_wait = "gateway_runtime_queue_max_wait_us";
    const ScopedEnvironmentOverride host("REDIS_HOST", kRedisHost);
    const ScopedEnvironmentOverride port("REDIS_PORT", std::to_string(redis_port_));
    const ScopedEnvironmentOverride password("REDIS_PASSWORD", "");
    const ScopedEnvironmentOverride key("REDIS_LEADERBOARD_KEY", kLeaderboardKey);
    const ScopedEnvironmentOverride directory("GATEWAY_SETTLEMENT_DIR",
                                              (test_dir_ / "settlements").string());
    const ScopedEnvironmentOverride login_limit("V2_RATE_LIMIT_LOGIN", "1000");
    gateway_http_port_ = reserve_fixture_port();
    ASSERT_NO_FATAL_FAILURE(start_redis());
    ASSERT_TRUE(start_all(true)) << startup_error();
    ASSERT_TRUE(wait_for_port(gateway_http_port_));
    SdkClient player;
    SdkClient opponent;
    ASSERT_TRUE(player.connect(kRedisHost, gateway_port_));
    ASSERT_TRUE(opponent.connect(kRedisHost, gateway_port_));
    ASSERT_TRUE(player.login("slow_player", "token:slow_player").ok);
    ASSERT_TRUE(opponent.login("slow_opponent", "token:slow_opponent").ok);
    ASSERT_TRUE(player.create_room("slow_active").ok);
    ASSERT_TRUE(opponent.join_room("slow_active").ok);
    ASSERT_TRUE(player.set_ready(true).ok);
    ASSERT_TRUE(opponent.set_ready(true).ok);
    ASSERT_TRUE(player.start_battle("slow_active").ok);
    ASSERT_TRUE(player.leaderboard_top(1).ok);

    const auto sample = [&](std::string_view name, Latencies& login_times, Latencies& room_times) {
        for (int i = 0; i < 12; ++i) {
            SdkClient probe;
            const auto user = std::string(name) + std::to_string(i);
            ASSERT_TRUE(probe.connect(kRedisHost, gateway_port_));
            auto start = Clock::now();
            ASSERT_TRUE(probe.login(user, "token:" + user, 2s).ok);
            login_times.push_back(Clock::now() - start);
            start = Clock::now();
            ASSERT_TRUE(probe.create_room(user, 2s).ok);
            room_times.push_back(Clock::now() - start);
        }
    };
    Latencies healthy_login, healthy_room, paused_login, paused_room;
    ASSERT_NO_FATAL_FAILURE(sample("slow_healthy_", healthy_login, healthy_room));
    const auto baseline_start = Clock::now();
    ASSERT_TRUE(player.send_battle_input("move:1,2", 2s).ok);
    const auto healthy_input = Clock::now() - baseline_start;
    const auto healthy_wait = settlement_metrics().at(queue_wait);

    auto& leaderboard = find_service("leaderboard")->process;
    struct ResumeService {
        v2_test::ProcessGuard& process;
        ~ResumeService() {
            (void)process.send_signal(SIGCONT);
        }
    } resume{leaderboard};
    // 保留 TCP 连接并暂停后端进程，让补交线程实际等待响应。
    ASSERT_TRUE(leaderboard.send_signal(SIGSTOP));
    auto finish = std::async(std::launch::async, [&] { finish_battle("slow_pending"); });
    ASSERT_EQ(finish.wait_for(3s), std::future_status::ready);
    finish.get();
    auto login_and_room =
        std::async(std::launch::async, [&] { sample("slow_paused_", paused_login, paused_room); });
    const auto paused_start = Clock::now();
    EXPECT_TRUE(player.send_battle_input("move:3,4", 2s).ok);
    const auto paused_input = Clock::now() - paused_start;
    login_and_room.get();
    ASSERT_EQ(paused_login.size(), healthy_login.size());
    ASSERT_EQ(paused_room.size(), healthy_room.size());
    const auto micros = [](Clock::duration duration) {
        return std::chrono::duration_cast<std::chrono::microseconds>(duration).count();
    };
    const auto p99 = [&](Latencies& times) {
        std::sort(times.begin(), times.end());
        return micros(times[(times.size() * 99 + 99) / 100 - 1]);
    };
    std::cout << "slow leaderboard login_p99_us=" << p99(healthy_login) << '/' << p99(paused_login)
              << " room_p99_us=" << p99(healthy_room) << '/' << p99(paused_room)
              << " battle_input_us=" << micros(healthy_input) << '/' << micros(paused_input)
              << " queue_max_us=" << healthy_wait << '/' << settlement_metrics().at(queue_wait)
              << '\n';
    ASSERT_TRUE(leaderboard.send_signal(SIGCONT));
    RedisClient redis({.host = kRedisHost, .port = redis_port_, .password = {}});
    ASSERT_TRUE(redis.reconnect());
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while (redis.llen(kLeaderboardEvents) != 2 && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(50ms);
    EXPECT_EQ(redis.llen(kLeaderboardEvents), 2);
}

TEST_F(RedisRecoveryTest, PermanentSettlementRejectSurvivesGatewayRestart) {
    using namespace std::chrono_literals;
    const auto directory = test_dir_ / "settlements";
    const ScopedEnvironmentOverride settlement_directory("GATEWAY_SETTLEMENT_DIR",
                                                         directory.string());
    gateway_http_port_ = reserve_fixture_port();
    v2::service::BackendServer backend(
        {.port = leaderboard_port_},
        {{"leaderboard_submit", [](const auto& req) {
              const auto payload = nlohmann::json::parse(req.payload);
              if (payload.at("user_id") == "mixed_first")
                  return v2::service::BackendEnvelope{.kind = v2::service::MessageKind::kError,
                                                      .error_code = -1004,
                                                      .payload = R"({"reason":"invalid_score"})"};
              return v2::service::BackendEnvelope{.kind = v2::service::MessageKind::kResponse,
                                                  .payload = R"({"status":"ok"})"};
          }}});
    // 保持其他后端为真实进程，只替换排行榜以精确返回永久拒绝。
    ASSERT_TRUE(start_service("login"));
    ASSERT_TRUE(start_service("room"));
    ASSERT_TRUE(start_service("battle"));
    backend.start();
    ASSERT_TRUE(start_service("gateway")) << startup_error();
    ASSERT_TRUE(wait_for_port(gateway_http_port_));
    ASSERT_NO_FATAL_FAILURE(finish_battle("mixed"));
    constexpr auto rejected_metric = "gateway_leaderboard_settlement_rejected_scores_total";
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    auto metrics = settlement_metrics();
    while ((metrics.at(kPendingMetric) != 0 || metrics.at(rejected_metric) != 1) &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(20ms);
        metrics = settlement_metrics();
    }
    EXPECT_EQ(metrics.at(kPendingMetric), 0U);
    EXPECT_EQ(metrics.at(rejected_metric), 1U);
    stop_service("gateway");
    ASSERT_TRUE(start_service("gateway"));
    std::vector<fs::path> rejected;
    for (const auto& file : fs::directory_iterator(directory)) {
        if (file.path().extension() == ".rejected")
            rejected.push_back(file.path());
    }
    ASSERT_EQ(rejected.size(), 1U);
    std::ifstream file(rejected.front());
    const auto record = nlohmann::json::parse(file);
    EXPECT_EQ(record.at("reason"), "invalid_score");
    EXPECT_EQ(record.at("score").at("user_id"), "mixed_first");
    EXPECT_TRUE(record.at("score").at("idempotency_key").is_string());
    EXPECT_TRUE(pending_records(directory).empty());
}

TEST_F(RedisRecoveryTest, CorruptSettlementNamesFileAndParseError) {
    const auto directory = test_dir_ / "settlements";
    const auto bad = directory / "00000000000000000001.pending";
    fs::create_directories(directory);
    std::ofstream(bad) << "{";
    v2::gateway::LeaderboardSettlementStore store(directory);
    try {
        (void)store.load();
        FAIL() << "Expected the corrupt record to stop recovery";
    } catch (const std::runtime_error& error) {
        const std::string reason = error.what();
        EXPECT_NE(reason.find(bad.string()), std::string::npos);
        EXPECT_NE(reason.find("parse_error"), std::string::npos);
    }
    EXPECT_TRUE(fs::exists(bad));
}

TEST_F(RedisRecoveryTest, SettlementByteLimitLeavesExistingRecordsRecoverable) {
    using v2::gateway::LeaderboardSettlementStore;
    const auto directory = test_dir_ / "settlements";
    const v2::gateway::LeaderboardSettlementBatch batch{
        .scores = {{.key = "key",
                    .user_id = "player",
                    .payload = R"({"idempotency_key":"key","user_id":"player","score":1})"}},
    };
    std::uint64_t bytes;
    {
        LeaderboardSettlementStore store(directory);
        ASSERT_EQ(store.append(batch), 1U);
        bytes = store.pending_bytes();
        ASSERT_GT(bytes, 1U);
    }
    LeaderboardSettlementStore store(directory, {.bytes = bytes - 1});
    const auto recovered = store.load();
    ASSERT_EQ(recovered.size(), 1U);
    EXPECT_EQ(store.pending_bytes(), bytes);
    EXPECT_THROW(store.append(batch), std::runtime_error);
    store.complete(recovered.front().sequence);
    EXPECT_EQ(store.pending_bytes(), 0U);
    EXPECT_THROW(store.append(batch), std::runtime_error);
    EXPECT_TRUE(pending_records(directory).empty());
}

TEST_F(RedisRecoveryTest, GatewayShutdownCancelsStalledSettlement) {
    using namespace std::chrono_literals;
    const ScopedEnvironmentOverride host("REDIS_HOST", kRedisHost);
    const ScopedEnvironmentOverride port("REDIS_PORT", std::to_string(redis_port_));
    const ScopedEnvironmentOverride password("REDIS_PASSWORD", "");
    const ScopedEnvironmentOverride key("REDIS_LEADERBOARD_KEY", kLeaderboardKey);
    const auto directory = test_dir_ / "settlements";
    const ScopedEnvironmentOverride settlement_directory("GATEWAY_SETTLEMENT_DIR",
                                                         directory.string());
    gateway_http_port_ = reserve_fixture_port();
    ASSERT_NO_FATAL_FAILURE(start_redis());
    ASSERT_TRUE(start_all(true)) << startup_error();
    ASSERT_TRUE(wait_for_port(gateway_http_port_));
    auto& leaderboard = find_service("leaderboard")->process;
    struct ResumeLeaderboard {
        v2_test::ProcessGuard& process;
        ~ResumeLeaderboard() {
            (void)process.send_signal(SIGCONT);
        }
    } resume{leaderboard};
    ASSERT_TRUE(leaderboard.send_signal(SIGSTOP));
    ASSERT_NO_FATAL_FAILURE(finish_battle("shutdown_pending"));
    constexpr auto requests = "gateway_backend_leaderboard_requests_total";
    const auto delivery_deadline = std::chrono::steady_clock::now() + 2s;
    while (settlement_metrics().at(requests) == 0 &&
           std::chrono::steady_clock::now() < delivery_deadline)
        std::this_thread::sleep_for(20ms);
    ASSERT_GT(settlement_metrics().at(requests), 0U);
    // 已开始投递再发关停信号，验证在途请求取消后原记录仍能重放。
    const auto before = pending_records(directory);
    ASSERT_EQ(before.size(), 1U);

    auto& gateway = find_service("gateway")->process;
    ASSERT_TRUE(gateway.send_signal(SIGTERM));
    const auto shutdown_deadline = std::chrono::steady_clock::now() + 3s;
    while (gateway.is_running() && std::chrono::steady_clock::now() < shutdown_deadline)
        std::this_thread::sleep_for(20ms);
    ASSERT_EQ(gateway.exit_code(), 0);
    EXPECT_EQ(pending_records(directory), before);

    ASSERT_TRUE(leaderboard.send_signal(SIGCONT));
    ASSERT_TRUE(start_service("gateway")) << startup_error();
    RedisClient redis({.host = kRedisHost, .port = redis_port_, .password = {}});
    const auto recovery_deadline = std::chrono::steady_clock::now() + 10s;
    while (!pending_records(directory).empty() &&
           std::chrono::steady_clock::now() < recovery_deadline)
        std::this_thread::sleep_for(50ms);
    EXPECT_TRUE(pending_records(directory).empty());
    EXPECT_EQ(redis.zcard(kLeaderboardKey), 2);
    EXPECT_EQ(redis.llen(kLeaderboardEvents), 2);
}

TEST_F(RedisRecoveryTest, SdkFullFlowWithExternalTokens) {
    using namespace std::chrono_literals;
    std::string public_key;
    ASSERT_NO_FATAL_FAILURE(make_test_signer(public_key));
    const ScopedEnvironmentOverride auth_mode("V2_LOGIN_AUTH_MODE", "external-jwt");
    const ScopedEnvironmentOverride auth_key("V2_LOGIN_JWT_PUBLIC_KEY", public_key);
    const ScopedEnvironmentOverride auth_issuer("V2_LOGIN_JWT_ISSUER", "gateway-rehearsal");
    const ScopedEnvironmentOverride auth_audience("V2_LOGIN_JWT_AUDIENCE", "gateway-sdk");
    const ScopedEnvironmentOverride settlement_directory("GATEWAY_SETTLEMENT_DIR",
                                                         (test_dir_ / "settlements").string());
    const ScopedEnvironmentOverride host("REDIS_HOST", kRedisHost);
    const ScopedEnvironmentOverride port("REDIS_PORT", std::to_string(redis_port_));
    const ScopedEnvironmentOverride password("REDIS_PASSWORD", "");
    const ScopedEnvironmentOverride key("REDIS_LEADERBOARD_KEY", kLeaderboardKey);
    ASSERT_NO_FATAL_FAILURE(start_redis());
    ASSERT_TRUE(start_all(true)) << startup_error();

    SdkClient untrusted;
    ASSERT_TRUE(untrusted.connect(kRedisHost, gateway_port_));
    EXPECT_FALSE(untrusted.login("external_alice", "token:external_alice").ok);
    untrusted.disconnect();

    const auto alice_file = (test_dir_ / "alice.jwt").string();
    const auto bob_file = (test_dir_ / "bob.jwt").string();
    std::ofstream alice_stream(alice_file);
    std::ofstream bob_stream(bob_file);
    alice_stream << login_token("external_alice") << '\n';
    bob_stream << login_token("external_bob") << '\n';
    alice_stream.close();
    bob_stream.close();
    ASSERT_TRUE(alice_stream.good());
    ASSERT_TRUE(bob_stream.good());

    const auto run_client = [&](const std::string& alice_token_file, int expected_status) {
        v2_test::ProcessGuard client(runtime_binary(SDK_FULL_FLOW_CLIENT_BINARY),
                                     {kRedisHost, std::to_string(gateway_port_), "--external-auth",
                                      "external_alice", alice_token_file, "external_bob",
                                      bob_file});
        ASSERT_TRUE(client.started()) << client.startup_error();
        const auto deadline = std::chrono::steady_clock::now() + 90s;
        while (client.is_running() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(100ms);
        }
        ASSERT_TRUE(client.exit_code().has_value()) << "SDK full-flow client did not exit";
        EXPECT_EQ(client.exit_code(), expected_status);
    };

    // 文件缺失属于用法错误，另一用户的签名令牌必须被目标 Login 拒绝。
    ASSERT_NO_FATAL_FAILURE(run_client((test_dir_ / "missing.jwt").string(), 2));
    ASSERT_NO_FATAL_FAILURE(run_client(bob_file, 1));
    ASSERT_NO_FATAL_FAILURE(run_client(alice_file, 0));
    RedisClient redis({.host = kRedisHost, .port = redis_port_, .password = {}});
    EXPECT_EQ(redis.zcard(kLeaderboardKey), 2);
}

TEST_F(RedisRecoveryTest, SingleNodeInstallUpgradeRollbackAndRestore) {
    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;
    const auto report_duration = [](std::string_view phase, Clock::time_point began) {
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - began).count();
        std::cout << "single_node " << phase << "_ms=" << elapsed << '\n';
    };
    const auto* baseline_binary_dir = std::getenv("GATEWAY_TEST_BASELINE_BINARY_DIR");
    const auto* candidate_binary_dir = std::getenv("GATEWAY_TEST_CANDIDATE_BINARY_DIR");
    if (!baseline_binary_dir && !candidate_binary_dir)
        GTEST_SKIP() << "Provide the installed baseline and candidate binary directories";
    ASSERT_NE(baseline_binary_dir, nullptr);
    ASSERT_NE(candidate_binary_dir, nullptr);
    const auto baseline = fs::canonical(baseline_binary_dir);
    const auto candidate = fs::canonical(candidate_binary_dir);
    ASSERT_NE(baseline, candidate);

    std::string public_key;
    ASSERT_NO_FATAL_FAILURE(make_test_signer(public_key));
    const ScopedEnvironmentOverride auth_mode("V2_LOGIN_AUTH_MODE", "external-jwt");
    const ScopedEnvironmentOverride auth_key("V2_LOGIN_JWT_PUBLIC_KEY", public_key);
    const ScopedEnvironmentOverride auth_issuer("V2_LOGIN_JWT_ISSUER", "gateway-rehearsal");
    const ScopedEnvironmentOverride auth_audience("V2_LOGIN_JWT_AUDIENCE", "gateway-sdk");

    const auto current = test_dir_ / "current";
    const auto next = test_dir_ / "current.next";
    const auto gateway_config = test_dir_ / "gateway.json";
    const auto settlements = test_dir_ / "settlements";
    const auto settlement_backup = test_dir_ / "settlement-backup";
    const ScopedEnvironmentOverride settlement_directory("GATEWAY_SETTLEMENT_DIR",
                                                         settlements.string());
    const auto activate = [&](const fs::path& binaries) {
        stop_all();
        const auto share = binaries.parent_path() / "share";
        const auto new_layout = share / "GatewayTerminalCpp";
        const auto config_root = (fs::exists(new_layout) ? new_layout : share / "boost_gateway") /
                                 "config/environments/local";
        std::ifstream installed_gateway(config_root / "gateway.json");
        ASSERT_TRUE(installed_gateway.is_open()) << config_root;
        auto config = nlohmann::json::parse(installed_gateway);
        for (const auto& [service, port] :
             std::map<std::string, std::uint16_t>{{"login", login_port_},
                                                  {"room", room_port_},
                                                  {"battle", battle_port_},
                                                  {"match", matchmaking_port_},
                                                  {"leaderboard", leaderboard_port_}}) {
            config["backends"][service] = {{"host", kRedisHost}, {"port", port}};
        }
        std::ofstream staged_gateway(gateway_config);
        staged_gateway << config;
        staged_gateway.close();
        ASSERT_TRUE(staged_gateway.good());
        ASSERT_TRUE(fs::is_regular_file(config_root / "leaderboard.json"));
        fs::create_directory_symlink(binaries, next);
        fs::rename(next, current);
        const ScopedEnvironmentOverride leaderboard_config(
            "LEADERBOARD_CONFIG_PATH", (config_root / "leaderboard.json").string());
        ASSERT_TRUE(start_all(true)) << startup_error();
    };

    const ScopedEnvironmentOverride binaries("GATEWAY_TEST_BINARY_DIR", current.string());
    const ScopedEnvironmentOverride gateway_config_path("CONFIG_PATH", gateway_config.string());
    const ScopedEnvironmentOverride host("REDIS_HOST", kRedisHost);
    const ScopedEnvironmentOverride port("REDIS_PORT", std::to_string(redis_port_));
    const ScopedEnvironmentOverride password("REDIS_PASSWORD", "");
    const ScopedEnvironmentOverride key("REDIS_LEADERBOARD_KEY", kLeaderboardKey);
    ASSERT_NO_FATAL_FAILURE(start_redis());

    SdkClient client;
    const auto connect = [&]() {
        ASSERT_TRUE(client.connect(kRedisHost, gateway_port_));
        EXPECT_FALSE(client.login(kPlayer, "token:development").ok);
        const auto login = client.login(kPlayer, login_token(kPlayer));
        ASSERT_TRUE(login.ok) << login.error_message;
    };

    auto phase_start = Clock::now();
    ASSERT_NO_FATAL_FAILURE(activate(baseline));
    ASSERT_NO_FATAL_FAILURE(connect());
    ASSERT_TRUE(client.leaderboard_submit(kPlayer, "Installed Player", kInitialScore).ok);
    ASSERT_NO_FATAL_FAILURE(expect_redis_score(kInitialScore));
    report_duration("baseline_verified", phase_start);

    phase_start = Clock::now();
    client.disconnect();
    ASSERT_NO_FATAL_FAILURE(activate(candidate));
    ASSERT_NO_FATAL_FAILURE(connect());
    ASSERT_NO_FATAL_FAILURE(expect_rank(client, kInitialScore));
    ASSERT_TRUE(client.leaderboard_submit(kPlayer, "Installed Player", kRecoveredScore).ok);
    ASSERT_NO_FATAL_FAILURE(expect_redis_score(kRecoveredScore));
    report_duration("upgrade_verified", phase_start);
    stop_service("leaderboard");
    ASSERT_NO_FATAL_FAILURE(finish_battle("rollback_pending"));
    const auto pending = pending_records(settlements);
    ASSERT_EQ(pending.size(), 1);

    client.disconnect();
    stop_all();
    // 网关停止后备份整个结算目录。后续恢复到另一目录并重放备份中的待补交批次。
    fs::copy(settlements, settlement_backup, fs::copy_options::recursive);
    const auto backup_records = pending_records(settlement_backup);
    ASSERT_EQ(backup_records.size(), pending.size());
    EXPECT_EQ(backup_records.begin()->second, pending.begin()->second);
    phase_start = Clock::now();
    ASSERT_NO_FATAL_FAILURE(activate(baseline));
    ASSERT_NO_FATAL_FAILURE(connect());
    ASSERT_NO_FATAL_FAILURE(expect_rank(client, kRecoveredScore));
    // 验证旧版能读取并补交候选包留下的记录。
    const auto rollback_deadline = std::chrono::steady_clock::now() + 10s;
    while (!pending_records(settlements).empty() &&
           std::chrono::steady_clock::now() < rollback_deadline)
        std::this_thread::sleep_for(50ms);
    ASSERT_TRUE(pending_records(settlements).empty());
    {
        RedisClient redis({.host = kRedisHost, .port = redis_port_, .password = {}});
        ASSERT_EQ(redis.llen(kLeaderboardEvents), 4);
    }
    report_duration("rollback_and_drain", phase_start);

    phase_start = Clock::now();
    client.disconnect();
    stop_all();
    redis_.terminate();
    ASSERT_EQ(redis_.exit_code(), 0);
    const auto backup = test_dir_ / "backup";
    fs::copy(redis_dir_, backup, fs::copy_options::recursive);
    redis_dir_ = test_dir_ / "restored";
    fs::copy(backup, redis_dir_, fs::copy_options::recursive);
    redis_port_ = reserve_fixture_port();
    const ScopedEnvironmentOverride restored_port("REDIS_PORT", std::to_string(redis_port_));
    ASSERT_NO_FATAL_FAILURE(start_redis());
    const auto restored_settlements = test_dir_ / "settlements-restored";
    fs::copy(settlement_backup, restored_settlements, fs::copy_options::recursive);
    const ScopedEnvironmentOverride restored_settlement_directory("GATEWAY_SETTLEMENT_DIR",
                                                                  restored_settlements.string());
    ASSERT_NO_FATAL_FAILURE(activate(candidate));
    ASSERT_NO_FATAL_FAILURE(connect());
    ASSERT_NO_FATAL_FAILURE(expect_rank(client, kRecoveredScore));
    RedisClient redis({.host = kRedisHost, .port = redis_port_, .password = {}});
    ASSERT_TRUE(redis.reconnect());
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while (!pending_records(restored_settlements).empty() &&
           std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(50ms);
    ASSERT_TRUE(pending_records(restored_settlements).empty());
    EXPECT_TRUE(redis.zscore(kLeaderboardKey, "rollback_pending_first"));
    EXPECT_TRUE(redis.zscore(kLeaderboardKey, "rollback_pending_second"));
    EXPECT_EQ(redis.llen(kLeaderboardEvents), 4);
    for (const char* player : {"rollback_pending_first", "rollback_pending_second"}) {
        const auto rank = client.leaderboard_rank(player);
        ASSERT_TRUE(rank.ok) << rank.error_message;
        EXPECT_EQ(nlohmann::json::parse(rank.response_body).value("user_id", ""), player);
    }
    report_duration("restore_and_replay", phase_start);
}

TEST_F(RedisRecoveryTest, InstalledRaftRollsVersionsAndResumesSettlements) {
    using namespace std::chrono_literals;
    const auto* baseline = std::getenv("GATEWAY_TEST_BASELINE_BINARY_DIR");
    const auto* candidate = std::getenv("GATEWAY_TEST_CANDIDATE_BINARY_DIR");
    if (!baseline && !candidate)
        GTEST_SKIP() << "Provide both installed package binary directories";
    ASSERT_NE(baseline, nullptr);
    ASSERT_NE(candidate, nullptr);
    const std::array ports{reserve_fixture_port(), reserve_fixture_port(), reserve_fixture_port()};
    auto peers = nlohmann::json::array();
    for (std::size_t i = 0; i < ports.size(); ++i)
        peers.push_back(
            {{"id", "rank-" + std::to_string(i)}, {"host", kRedisHost}, {"port", ports[i]}});
    std::array<v2_test::ProcessGuard, ports.size()> processes;
    const auto activate = [&](std::size_t index, const fs::path& binaries, bool enabled) {
        processes[index].terminate();
        const auto id = "rank-" + std::to_string(index);
        const auto storage = test_dir_ / id;
        fs::create_directories(storage);
        const auto config = test_dir_ / (id + ".json");
        std::ofstream(config) << nlohmann::json{
            {"service", {{"name", "leaderboard"}, {"port", ports[index]}}},
            {"raft",
             {{"node_id", id},
              {"storage_dir", storage.string()},
              {"peers", peers},
              {"leaderboard_settlement_enabled", enabled},
              {"election_timeout_min_ms", 200},
              {"election_timeout_max_ms", 500},
              {"heartbeat_interval_ms", 50}}}};
        processes[index] = v2_test::ProcessGuard((binaries / "v2_leaderboard_backend").string(),
                                                 {"--config", config.string()});
        ASSERT_TRUE(processes[index].started()) << processes[index].startup_error();
        ASSERT_TRUE(wait_for_port(ports[index]));
    };
    const auto request = [&](std::size_t index, const std::string& type,
                             const nlohmann::json& body) {
        v2::service::BackendConnection connection({.host = kRedisHost, .port = ports[index]});
        if (!processes[index].is_running() || !connection.connect())
            return std::optional<v2::service::BackendEnvelope>{};
        return connection.send_request({.target_service = v2::service::ServiceId::kLeaderboard,
                                        .kind = v2::service::MessageKind::kRequest,
                                        .payload = body.dump(),
                                        .message_type = type});
    };
    const auto submit = [&](const nlohmann::json& body) -> std::optional<std::size_t> {
        const auto deadline = std::chrono::steady_clock::now() + 10s;
        while (std::chrono::steady_clock::now() < deadline) {
            for (std::size_t index = 0; index < ports.size(); ++index) {
                const auto reply = request(index, "leaderboard_submit", body);
                if (reply && reply->kind == v2::service::MessageKind::kResponse)
                    return index;
            }
            std::this_thread::sleep_for(50ms);
        }
        return std::nullopt;
    };
    const auto expect_score = [&](std::size_t index, int expected) {
        const auto deadline = std::chrono::steady_clock::now() + 10s;
        while (std::chrono::steady_clock::now() < deadline) {
            const auto reply = request(index, "leaderboard_rank", {{"user_id", kPlayer}});
            if (reply && reply->kind == v2::service::MessageKind::kResponse &&
                nlohmann::json::parse(reply->payload).value("score", 0) == expected)
                return;
            std::this_thread::sleep_for(50ms);
        }
        FAIL() << "Node " << index << " did not reach score " << expected;
    };
    const auto manual = [](int score) {
        return nlohmann::json{{"user_id", kPlayer}, {"score", score}};
    };
    const auto settlement = [&](int score, const char* id) {
        auto body = manual(score);
        body["source"] = "battle_settlement";
        body["idempotency_key"] = id;
        return body;
    };
    for (std::size_t i = 0; i < ports.size(); ++i)
        ASSERT_NO_FATAL_FAILURE(activate(i, baseline, false));
    ASSERT_TRUE(submit(manual(100)));
    for (std::size_t i = 0; i < ports.size(); ++i) {
        ASSERT_NO_FATAL_FAILURE(activate(i, candidate, false));
        ASSERT_NO_FATAL_FAILURE(expect_score(i, 100));
    }
    // 新日志尚未启用时，演练兼容旧安装包的回滚和再次升级。
    ASSERT_NO_FATAL_FAILURE(activate(0, baseline, false));
    ASSERT_NO_FATAL_FAILURE(expect_score(0, 100));
    ASSERT_NO_FATAL_FAILURE(activate(0, candidate, false));
    for (std::size_t i = 0; i < ports.size(); ++i) {
        ASSERT_NO_FATAL_FAILURE(activate(i, candidate, true));
        ASSERT_NO_FATAL_FAILURE(expect_score(i, 100));
    }

    // 先让旧主提交高分，再由新主处理迟到的低分和已提交键的重投。
    const auto leader = submit(settlement(200, "raft:new"));
    ASSERT_TRUE(leader);
    processes[*leader].kill();
    const auto elected = submit(settlement(150, "raft:late"));
    ASSERT_TRUE(elected);
    EXPECT_NE(*elected, *leader);
    ASSERT_NO_FATAL_FAILURE(expect_score(*elected, 200));
    ASSERT_TRUE(submit(manual(90)));
    ASSERT_TRUE(submit(settlement(200, "raft:new")));
    ASSERT_NO_FATAL_FAILURE(expect_score(*elected, 90));
    ASSERT_NO_FATAL_FAILURE(activate(*leader, candidate, true));
    ASSERT_NO_FATAL_FAILURE(expect_score(*leader, 90));
}

TEST_F(RedisRecoveryTest, InstalledGatewayDrainsSettlementsAfterRaftLeadershipChanges) {
    using namespace std::chrono_literals;
    const auto* candidate = std::getenv("GATEWAY_TEST_CANDIDATE_BINARY_DIR");
    if (!candidate)
        GTEST_SKIP() << "Provide the candidate package binary directory";
    const ScopedEnvironmentOverride binaries("GATEWAY_TEST_BINARY_DIR", candidate);
    const auto directory = test_dir_ / "settlements";
    const auto gateway_config = test_dir_ / "gateway.json";
    const ScopedEnvironmentOverride config_path("CONFIG_PATH", gateway_config.string());
    const ScopedEnvironmentOverride settlements("GATEWAY_SETTLEMENT_DIR", directory.string());
    const std::array ports{leaderboard_port_, reserve_fixture_port(), reserve_fixture_port()};
    auto raft_peers = nlohmann::json::array();
    auto gateway_peers = nlohmann::json::array();
    for (std::size_t i = 0; i < ports.size(); ++i) {
        raft_peers.push_back(
            {{"id", "rank-" + std::to_string(i)}, {"host", kRedisHost}, {"port", ports[i]}});
        gateway_peers.push_back({{"host", kRedisHost}, {"port", ports[i]}});
    }
    std::ofstream(gateway_config) << nlohmann::json{
        {"backends",
         {{"leaderboard",
           {{"host", kRedisHost}, {"port", leaderboard_port_}, {"raft_peers", gateway_peers}}}}}};

    std::array<v2_test::ProcessGuard, ports.size()> nodes;
    const auto start_node = [&](std::size_t index) {
        const auto path = test_dir_ / ("raft-" + std::to_string(index) + ".json");
        const auto storage = test_dir_ / ("state-" + std::to_string(index));
        fs::create_directories(storage);
        std::ofstream(path) << nlohmann::json{
            {"service", {{"name", "leaderboard"}, {"port", ports[index]}}},
            {"raft",
             {{"node_id", "rank-" + std::to_string(index)},
              {"storage_dir", storage.string()},
              {"peers", raft_peers},
              {"leaderboard_settlement_enabled", true},
              {"election_timeout_min_ms", 200},
              {"election_timeout_max_ms", 500},
              {"heartbeat_interval_ms", 50}}}};
        nodes[index] = v2_test::ProcessGuard(
            (fs::path(candidate) / "v2_leaderboard_backend").string(), {"--config", path.string()});
        ASSERT_TRUE(nodes[index].started()) << nodes[index].startup_error();
        ASSERT_TRUE(wait_for_port(ports[index]));
    };
    for (std::size_t i = 0; i < ports.size(); ++i)
        ASSERT_NO_FATAL_FAILURE(start_node(i));
    ASSERT_TRUE(start_service("login"));
    ASSERT_TRUE(start_service("room"));
    ASSERT_TRUE(start_service("battle"));
    ASSERT_TRUE(start_service("gateway")) << startup_error();

    SdkClient client;
    ASSERT_TRUE(client.connect(kRedisHost, gateway_port_));
    ASSERT_TRUE(client.login(kPlayer, "token:raft").ok);
    const auto submit = [&](int score) {
        const auto deadline = std::chrono::steady_clock::now() + 12s;
        while (std::chrono::steady_clock::now() < deadline) {
            if (client.leaderboard_submit(kPlayer, "Raft player", score, 2s).ok)
                return;
            std::this_thread::sleep_for(100ms);
        }
        FAIL() << "Gateway could not route leaderboard write";
    };
    ASSERT_NO_FATAL_FAILURE(submit(100));
    const auto drain = [&] {
        const auto deadline = std::chrono::steady_clock::now() + 15s;
        while (!pending_records(directory).empty() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(50ms);
        ASSERT_TRUE(pending_records(directory).empty());
    };
    ASSERT_NO_FATAL_FAILURE(finish_battle("raft_before"));
    ASSERT_NO_FATAL_FAILURE(drain());

    std::optional<std::size_t> old_leader;
    for (std::size_t i = 0; i < ports.size(); ++i) {
        v2::service::BackendConnection connection({.host = kRedisHost, .port = ports[i]});
        ASSERT_TRUE(connection.connect());
        const auto response = connection.send_request({
            .target_service = v2::service::ServiceId::kLeaderboard,
            .kind = v2::service::MessageKind::kRequest,
            .payload = R"({"user_id":"leader_probe","score":1})",
            .message_type = "leaderboard_submit",
        });
        if (response && response->kind == v2::service::MessageKind::kResponse) {
            old_leader = i;
            break;
        }
    }
    ASSERT_TRUE(old_leader);
    const auto follower = (*old_leader + 1) % ports.size();
    // 旧主保持离线，让剩余节点恢复多数并重新选主。
    nodes[*old_leader].kill();
    nodes[follower].kill();
    ASSERT_NO_FATAL_FAILURE(finish_battle("raft_during"));
    ASSERT_EQ(pending_records(directory).size(), 1U);
    ASSERT_NO_FATAL_FAILURE(start_node(follower));
    ASSERT_NO_FATAL_FAILURE(drain());
    ASSERT_NO_FATAL_FAILURE(submit(200));
    ASSERT_NO_FATAL_FAILURE(start_node(*old_leader));
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    bool recovered = false;
    while (std::chrono::steady_clock::now() < deadline) {
        const auto result = client.leaderboard_rank(kPlayer, 2s);
        const auto first = client.leaderboard_rank("raft_during_first", 2s);
        const auto second = client.leaderboard_rank("raft_during_second", 2s);
        if (result.ok && first.ok && second.ok &&
            nlohmann::json::parse(result.response_body).value("score", 0) == 200) {
            recovered = true;
            break;
        }
        std::this_thread::sleep_for(100ms);
    }
    EXPECT_TRUE(recovered);
}

TEST_F(RedisRecoveryTest, SettlementSoakRecordsLatencyAndRecovery) {
    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;
    const auto* duration = std::getenv("GATEWAY_TEST_SOAK_SECONDS");
    if (!duration)
        GTEST_SKIP() << "Set GATEWAY_TEST_SOAK_SECONDS to run the settlement workload";
    const auto run_for = std::chrono::seconds(std::stoi(duration));
    ASSERT_GE(run_for, 15s);
    const auto* workload_env = std::getenv("GATEWAY_TEST_SOAK_WORKLOAD");
    const std::string_view workload = workload_env ? workload_env : "unique";
    const bool reconnect = workload == "reconnect";
    const bool reuse = workload == "reuse";
    const bool verify_reclamation = std::getenv("GATEWAY_TEST_SOAK_VERIFY_RECLAMATION") != nullptr;
    ASSERT_TRUE(reconnect || reuse || workload == "unique") << workload;
    const ScopedEnvironmentOverride host("REDIS_HOST", kRedisHost);
    const ScopedEnvironmentOverride port("REDIS_PORT", std::to_string(redis_port_));
    const ScopedEnvironmentOverride password("REDIS_PASSWORD", "");
    const ScopedEnvironmentOverride key("REDIS_LEADERBOARD_KEY", kLeaderboardKey);
    const ScopedEnvironmentOverride rate("V2_RATE_LIMIT_LOGIN", "1000");
    const auto directory = test_dir_ / "settlements";
    const ScopedEnvironmentOverride settlement_directory("GATEWAY_SETTLEMENT_DIR",
                                                         directory.string());
    gateway_http_port_ = reserve_fixture_port();
    ASSERT_NO_FATAL_FAILURE(start_redis());
    ASSERT_TRUE(start_all(true)) << startup_error();
    ASSERT_TRUE(wait_for_port(gateway_http_port_));
    RedisClient redis({.host = kRedisHost, .port = redis_port_, .password = {}});
    const auto start = Clock::now();
    std::vector<std::int64_t> login_us, room_us, battle_us, drain_ms;
    constexpr auto pending_bytes_metric = "gateway_leaderboard_settlement_pending_bytes";
    std::uint64_t peak_batches = 0;
    std::uint64_t peak_bytes = 0;
    auto next_sample = start + 60s;
    const auto& gateway = find_service("gateway")->process;
    const auto initial_rss = gateway.resident_kib();
    ASSERT_TRUE(initial_rss);
    auto peak_rss = *initial_rss;
    const auto micros = [](auto delta) {
        return std::chrono::duration_cast<std::chrono::microseconds>(delta).count();
    };
    int battles = 0;
    int sample_minutes = 0;
    int probes = 0;
    const auto sample = [&](std::string_view phase, const auto& metrics) {
        const auto rss = gateway.resident_kib();
        ASSERT_TRUE(rss) << phase;
        const auto storage = sample_redis_storage(redis_port_);
        ASSERT_TRUE(storage) << "Redis INFO unavailable at " << phase;
        peak_rss = std::max(peak_rss, *rss);
        const auto batches = metrics.at(kPendingMetric);
        const auto bytes = metrics.at(pending_bytes_metric);
        peak_batches = std::max(peak_batches, batches);
        peak_bytes = std::max(peak_bytes, bytes);
        if (phase == "minute") {
            ++sample_minutes;
        }
        std::cout << "settlement soak sample phase=" << phase
                  << " elapsed_s=" << micros(Clock::now() - start) / 1000000
                  << " battles=" << battles << " probes=" << probes << " gateway_rss_kib=" << *rss
                  << " redis_used_memory_bytes=" << storage->used_memory_bytes
                  << " redis_aof_bytes=" << storage->aof_bytes << " pending_batches=" << batches
                  << " pending_bytes=" << bytes << " oldest_age_ms=" << metrics.at(kAgeMetric)
                  << " connection_buckets=" << metrics.at("gateway_rate_limit_connection_buckets")
                  << " user_buckets=" << metrics.at("gateway_rate_limit_user_buckets")
                  << " battle_completion_records="
                  << metrics.at("gateway_battle_completion_records")
                  << " settlement_keys=" << metrics.at("gateway_leaderboard_settlement_keys")
                  << std::endl;
    };
    ASSERT_NO_FATAL_FAILURE(sample("start", settlement_metrics()));
    const auto probe = [&](const std::string& user, const std::string& room) {
        SdkClient client;
        ASSERT_TRUE(client.connect(kRedisHost, gateway_port_));
        auto measured_at = Clock::now();
        ASSERT_TRUE(client.login(user, "token:" + user).ok);
        login_us.push_back(micros(Clock::now() - measured_at));
        measured_at = Clock::now();
        ASSERT_TRUE(client.create_room(room).ok);
        room_us.push_back(micros(Clock::now() - measured_at));
        ASSERT_TRUE(client.leave_room(room).ok);
        ++probes;
    };
    const auto play = [&] {
        const auto name = "soak_" + std::to_string(probes);
        if (!reconnect) {
            const auto measured_at = Clock::now();
            ASSERT_NO_FATAL_FAILURE(finish_battle(name, reuse ? "soak_reused" : ""));
            ++battles;
            battle_us.push_back(micros(Clock::now() - measured_at));
        }
        const auto probe_room = "probe_" + name;
        ASSERT_NO_FATAL_FAILURE(
            probe(reconnect || reuse ? "probe_reused" : probe_room, probe_room));
        const auto metrics = settlement_metrics();
        peak_batches = std::max(peak_batches, metrics.at(kPendingMetric));
        peak_bytes = std::max(peak_bytes, metrics.at(pending_bytes_metric));
        if (const auto rss = gateway.resident_kib()) {
            peak_rss = std::max(peak_rss, *rss);
        }
        // 定期打印当前值。峰值继续从每场对局后采集，避免漏掉两次输出之间的积压。
        if (Clock::now() >= next_sample) {
            ASSERT_NO_FATAL_FAILURE(sample("minute", metrics));
            next_sample += 60s;
        }
    };
    // 每轮先积压五场对局，再记录恢复时间，剩余时段继续运行健康负载。
    if (reconnect) {
        while (Clock::now() < start + run_for) {
            ASSERT_NO_FATAL_FAILURE(play());
            std::this_thread::sleep_for(350ms);
        }
    }
    for (int cycle = 0; !reconnect && cycle < 3; ++cycle) {
        stop_service("leaderboard");
        for (int i = 0; i < 5; ++i)
            ASSERT_NO_FATAL_FAILURE(play());
        ASSERT_EQ(pending_records(directory).size(), 5U);
        const auto offline = settlement_metrics();
        ASSERT_EQ(offline.at(kPendingMetric), 5U);
        ASSERT_GT(offline.at(pending_bytes_metric), 0U);
        ASSERT_NO_FATAL_FAILURE(sample("offline", offline));
        const auto restored = Clock::now();
        ASSERT_TRUE(start_service("leaderboard")) << startup_error();
        const auto deadline = restored + 40s;
        auto recovered = settlement_metrics();
        while (recovered.at(kPendingMetric) && Clock::now() < deadline) {
            std::this_thread::sleep_for(50ms);
            recovered = settlement_metrics();
        }
        ASSERT_EQ(recovered.at(kPendingMetric), 0U);
        ASSERT_EQ(recovered.at(pending_bytes_metric), 0U);
        drain_ms.push_back(micros(Clock::now() - restored) / 1000);
        ASSERT_NO_FATAL_FAILURE(sample("recovered", recovered));
        const auto next_cycle = start + (run_for * (cycle + 1)) / 3;
        while (Clock::now() < next_cycle) {
            ASSERT_NO_FATAL_FAILURE(play());
            std::this_thread::sleep_for(350ms);
        }
    }
    const auto deadline = Clock::now() + 10s;
    while (settlement_metrics().at(kPendingMetric) && Clock::now() < deadline)
        std::this_thread::sleep_for(50ms);
    EXPECT_TRUE(pending_records(directory).empty());
    const auto leaderboard_members = redis.zcard(kLeaderboardKey);
    const auto leaderboard_events = redis.llen(kLeaderboardEvents);
    const auto expected_members = reuse ? 2 : battles * 2;
    EXPECT_EQ(leaderboard_members, expected_members);
    const auto applied_settlements = redis.hlen(std::string(kLeaderboardKey) + ":settlements");
    EXPECT_EQ(applied_settlements, battles * 2);
    // 固定用户反复结算时，只有榜单实际变更才产生事件。
    if (reuse) {
        EXPECT_GE(leaderboard_events, expected_members);
        EXPECT_LE(leaderboard_events, applied_settlements);
    } else {
        EXPECT_EQ(leaderboard_events, applied_settlements);
    }
    const auto p99 = [](std::vector<std::int64_t>& values) {
        if (values.empty()) {
            return std::int64_t{0};
        }
        std::sort(values.begin(), values.end());
        return values[(values.size() * 99 + 99) / 100 - 1];
    };
    auto metrics = settlement_metrics();
    if (verify_reclamation) {
        // 最后一个连接的关闭事件由网关线程处理，等它消费后再断言。
        const auto closed_by = Clock::now() + 2s;
        while (metrics.at("gateway_rate_limit_connection_buckets") && Clock::now() < closed_by) {
            std::this_thread::sleep_for(20ms);
            metrics = settlement_metrics();
        }
        EXPECT_EQ(metrics.at("gateway_rate_limit_connection_buckets"), 0U);
        EXPECT_EQ(metrics.at("gateway_battle_completion_records"), 0U);
        EXPECT_EQ(metrics.at("gateway_leaderboard_settlement_keys"), 0U);
        if (reconnect || reuse) {
            EXPECT_LE(metrics.at("gateway_rate_limit_user_buckets"), reuse ? 3U : 1U);
        }
    }
    EXPECT_EQ(metrics.at(kPendingMetric), 0U);
    EXPECT_EQ(metrics.at(pending_bytes_metric), 0U);
    ASSERT_NO_FATAL_FAILURE(sample("end", metrics));
    const auto final_rss = gateway.resident_kib();
    ASSERT_TRUE(final_rss);
    const auto elapsed_seconds = micros(Clock::now() - start) / 1000000;

    // 只计重新启动到首个榜单查询成功的时间，排除优雅停止耗时。
    redis_.terminate();
    ASSERT_EQ(redis_.exit_code(), 0);
    const auto restart_at = Clock::now();
    ASSERT_NO_FATAL_FAILURE(start_redis());
    RedisClient recovered_redis({.host = kRedisHost, .port = redis_port_, .password = {}});
    auto recovered_members = recovered_redis.zcard(kLeaderboardKey);
    while (recovered_members < 0 && Clock::now() - restart_at < 10s) {
        std::this_thread::sleep_for(20ms);
        recovered_members = recovered_redis.zcard(kLeaderboardKey);
    }
    const auto redis_restart_ms = micros(Clock::now() - restart_at) / 1000;
    ASSERT_EQ(recovered_members, leaderboard_members);
    EXPECT_EQ(recovered_redis.llen(kLeaderboardEvents), leaderboard_events);
    EXPECT_EQ(recovered_redis.hlen(std::string(kLeaderboardKey) + ":settlements"),
              applied_settlements);
    ASSERT_NO_FATAL_FAILURE(sample("redis_restarted", settlement_metrics()));

    std::cout << "settlement soak seconds=" << elapsed_seconds << " workload=" << workload
              << " battles=" << battles << " probes=" << probes
              << " leaderboard_members=" << leaderboard_members
              << " leaderboard_events=" << leaderboard_events
              << " applied_settlements=" << applied_settlements << " samples=" << sample_minutes
              << " peak_batches=" << peak_batches << " peak_bytes=" << peak_bytes
              << " gateway_rss_kib=" << *initial_rss << '/' << std::max(peak_rss, *final_rss) << '/'
              << *final_rss << " login_p99_us=" << p99(login_us) << " room_p99_us=" << p99(room_us)
              << " battle_flow_p99_us=" << p99(battle_us)
              << " gateway_queue_wait_max_us=" << metrics.at("gateway_runtime_queue_max_wait_us")
              << " redis_restart_ms=" << redis_restart_ms;
    if (!reconnect) {
        std::cout << " drain_ms=" << drain_ms[0] << '/' << drain_ms[1] << '/' << drain_ms[2];
    }
    std::cout << '\n';
}

} // namespace
