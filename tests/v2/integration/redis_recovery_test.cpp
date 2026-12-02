#include "multi_process_test.h"

#include "boost_gateway/sdk/client.h"
#include "v2/service/backend_connection.h"
#include "v2/service/error_codes.h"
#include "v3/persistence/redis_client.h"

#include <nlohmann/json.hpp>

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <map>
#include <optional>
#include <signal.h>
#include <string>
#include <system_error>
#include <thread>

namespace {

constexpr auto kRedisHost = "127.0.0.1";
constexpr auto kLeaderboardKey = "gateway_test_leaderboard";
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

    std::filesystem::path test_dir_;
    std::filesystem::path redis_dir_;
    v2_test::ProcessGuard redis_;
    std::uint16_t redis_port_ = 0;
};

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
            .payload = nlohmann::json{{"user_id", user}, {"score", score}, {"idempotency_key", key}}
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

    // Concurrent backend sessions must hold separate Redis connections.
    auto another_player = std::async(std::launch::async, settle, "other_player", 1, "battle:other");
    const auto settled = settle(kPlayer, kRecoveredScore, "battle:player");
    const auto other_result = another_player.get();
    ASSERT_TRUE(settled);
    ASSERT_TRUE(other_result);
    EXPECT_EQ(settled->kind, v2::service::MessageKind::kResponse);
    EXPECT_EQ(other_result->kind, v2::service::MessageKind::kResponse);
    EXPECT_FALSE(nlohmann::json::parse(settled->payload).value("idempotent", false));

    stop_service("leaderboard");
    ASSERT_TRUE(start_service("leaderboard")) << startup_error();
    const auto duplicate = settle(kPlayer, 1111, "battle:player");
    ASSERT_TRUE(duplicate);
    ASSERT_EQ(duplicate->kind, v2::service::MessageKind::kResponse);
    EXPECT_TRUE(nlohmann::json::parse(duplicate->payload).value("idempotent", false));
    ASSERT_NO_FATAL_FAILURE(expect_rank(client, kRecoveredScore));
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

        // Restore the same record to model a crash after Redis committed but before cleanup.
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

TEST_F(RedisRecoveryTest, SingleNodeInstallUpgradeRollbackAndRestore) {
    namespace fs = std::filesystem;
    const auto* baseline_binary_dir = std::getenv("GATEWAY_TEST_BASELINE_BINARY_DIR");
    const auto* candidate_binary_dir = std::getenv("GATEWAY_TEST_CANDIDATE_BINARY_DIR");
    if (!baseline_binary_dir && !candidate_binary_dir)
        GTEST_SKIP() << "Provide the installed baseline and candidate binary directories";
    ASSERT_NE(baseline_binary_dir, nullptr);
    ASSERT_NE(candidate_binary_dir, nullptr);
    const auto baseline = fs::canonical(baseline_binary_dir);
    const auto candidate = fs::canonical(candidate_binary_dir);
    ASSERT_NE(baseline, candidate);

    const auto current = test_dir_ / "current";
    const auto next = test_dir_ / "current.next";
    const auto gateway_config = test_dir_ / "gateway.json";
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
        ASSERT_TRUE(client.login(kPlayer, std::string("token:") + kPlayer).ok);
    };

    ASSERT_NO_FATAL_FAILURE(activate(baseline));
    ASSERT_NO_FATAL_FAILURE(connect());
    ASSERT_TRUE(client.leaderboard_submit(kPlayer, "Installed Player", kInitialScore).ok);
    ASSERT_NO_FATAL_FAILURE(expect_redis_score(kInitialScore));

    client.disconnect();
    ASSERT_NO_FATAL_FAILURE(activate(candidate));
    ASSERT_NO_FATAL_FAILURE(connect());
    ASSERT_NO_FATAL_FAILURE(expect_rank(client, kInitialScore));
    ASSERT_TRUE(client.leaderboard_submit(kPlayer, "Installed Player", kRecoveredScore).ok);
    ASSERT_NO_FATAL_FAILURE(expect_redis_score(kRecoveredScore));

    client.disconnect();
    ASSERT_NO_FATAL_FAILURE(activate(baseline));
    ASSERT_NO_FATAL_FAILURE(connect());
    ASSERT_NO_FATAL_FAILURE(expect_rank(client, kRecoveredScore));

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
    ASSERT_NO_FATAL_FAILURE(activate(candidate));
    ASSERT_NO_FATAL_FAILURE(connect());
    ASSERT_NO_FATAL_FAILURE(expect_rank(client, kRecoveredScore));
}

} // namespace
