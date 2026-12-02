#include "multi_process_test.h"

#include "boost_gateway/sdk/client.h"
#include "v3/persistence/redis_client.h"

#include <nlohmann/json.hpp>

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>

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
        redis_dir_ = path;
    }

    void TearDown() override {
        MultiProcessFixture::TearDown();
        redis_.terminate();
        if (!redis_dir_.empty()) {
            std::error_code error;
            std::filesystem::remove_all(redis_dir_, error);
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
}

} // namespace
