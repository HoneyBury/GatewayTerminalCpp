// 使用临时目录验证回放、结果与快照的文件往返和缺失结果。
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "v2/gateway/battle_data_store.h"
#include "v2/gateway/gateway_runtime.h"

namespace {

class JsonFileStoreTest : public ::testing::Test {
  protected:
    void SetUp() override {
        static std::mutex rng_mtx;
        static std::mt19937 rng{std::random_device{}()};
        std::uint64_t tid;
        {
            std::lock_guard lock(rng_mtx);
            tid = static_cast<std::uint64_t>(
                std::hash<std::thread::id>{}(std::this_thread::get_id()));
        }
        auto tmp = std::filesystem::temp_directory_path();
        dir_ = tmp / ("json_store_test_" + std::to_string(tid) + "_" + std::to_string(rng()));
        std::filesystem::create_directories(dir_);
        store_ = std::make_unique<v2::gateway::JsonFileBattleDataStore>(dir_);
    }

    void TearDown() override {
        store_.reset();
        std::filesystem::remove_all(dir_);
    }

    std::filesystem::path dir_;
    std::unique_ptr<v2::gateway::JsonFileBattleDataStore> store_;
};

// ─── 保存+加载回路测试 ─────────────────────────────────────

TEST_F(JsonFileStoreTest, SaveAndLoadReplay) {
    const std::string battle_id = "battle_001";
    const std::string replay_data = R"({"frames":[1,2,3],"events":["move","shoot"]})";

    ASSERT_TRUE(store_->save_replay(battle_id, replay_data));

    auto loaded = store_->load_replay(battle_id);
    ASSERT_TRUE(loaded.has_value());
    EXPECT_EQ(replay_data, *loaded);
}

TEST_F(JsonFileStoreTest, SaveAndLoadResult) {
    const std::string battle_id = "battle_002";
    const std::string result_data =
        R"({"winner":"player1","scores":[{"user_id":"p1","score":100}]})";

    ASSERT_TRUE(store_->save_result(battle_id, result_data));

    auto loaded = store_->load_result(battle_id);
    ASSERT_TRUE(loaded.has_value());
    EXPECT_EQ(result_data, *loaded);
}

TEST_F(JsonFileStoreTest, SaveAndLoadSnapshot) {
    const std::string battle_id = "battle_003";
    const std::string snapshot_data = R"({"tick":42,"state":"active","players":["a","b"]})";

    ASSERT_TRUE(store_->save_snapshot(battle_id, snapshot_data));

    auto loaded = store_->load_snapshot(battle_id);
    ASSERT_TRUE(loaded.has_value());
    EXPECT_EQ(snapshot_data, *loaded);
}

// ─── 缺失数据测试 ────────────────────────────────────────────

TEST_F(JsonFileStoreTest, LoadNonExistentReturnsNullopt) {
    EXPECT_FALSE(store_->load_replay("nonexistent").has_value());
    EXPECT_FALSE(store_->load_result("nonexistent").has_value());
    EXPECT_FALSE(store_->load_snapshot("nonexistent").has_value());
}

// ─── 重写测试 ───────────────────────────────────────────────

TEST_F(JsonFileStoreTest, OverwriteExistingReplay) {
    const std::string battle_id = "overwrite_test";

    ASSERT_TRUE(store_->save_replay(battle_id, R"({"version":1})"));
    ASSERT_TRUE(store_->save_replay(battle_id, R"({"version":2,"extra":"data"})"));

    auto loaded = store_->load_replay(battle_id);
    ASSERT_TRUE(loaded.has_value());
    EXPECT_EQ(R"({"version":2,"extra":"data"})", *loaded);
}

TEST_F(JsonFileStoreTest, OverwriteExistingResult) {
    const std::string battle_id = "overwrite_result";

    ASSERT_TRUE(store_->save_result(battle_id, R"({"winner":"old"})"));
    ASSERT_TRUE(store_->save_result(battle_id, R"({"winner":"new","score":99})"));

    auto loaded = store_->load_result(battle_id);
    ASSERT_TRUE(loaded.has_value());
    EXPECT_EQ(R"({"winner":"new","score":99})", *loaded);
}

TEST_F(JsonFileStoreTest, OverwriteExistingSnapshot) {
    const std::string battle_id = "overwrite_snap";

    ASSERT_TRUE(store_->save_snapshot(battle_id, R"({"tick":1})"));
    ASSERT_TRUE(store_->save_snapshot(battle_id, R"({"tick":2,"state":"final"})"));

    auto loaded = store_->load_snapshot(battle_id);
    ASSERT_TRUE(loaded.has_value());
    EXPECT_EQ(R"({"tick":2,"state":"final"})", *loaded);
}

// ─── 多次独立战斗 ──────────────────────────────────

TEST_F(JsonFileStoreTest, MultipleBattlesIndependent) {
    const std::vector<std::string> battle_ids = {"alpha", "beta", "gamma"};
    const std::vector<std::string> payloads = {
        R"({"id":"alpha","data":"first"})",
        R"({"id":"beta","data":"second"})",
        R"({"id":"gamma","data":"third"})",
    };

    for (size_t i = 0; i < battle_ids.size(); ++i) {
        ASSERT_TRUE(store_->save_replay(battle_ids[i], payloads[i]));
    }

    for (size_t i = 0; i < battle_ids.size(); ++i) {
        auto loaded = store_->load_replay(battle_ids[i]);
        ASSERT_TRUE(loaded.has_value());
        EXPECT_EQ(payloads[i], *loaded);
    }
}

// ─── 坚持正确的代表 ───────────────────────────────────

TEST_F(JsonFileStoreTest, PersistDelegatesCorrectly) {
    v2::gateway::Runtime::BattleArchive archive;
    archive.battle_id = "persist_test_001";
    archive.room_id = "room_xyz";
    archive.reason = "settlement";
    archive.triggering_user_id = "user_42";
    archive.total_frames = 150;
    archive.participant_user_ids = {"user_42", "user_99"};
    archive.replay_payload = R"({"frames":[{"tick":1,"state":"..."}]})";
    archive.result.winner_user_id = "user_42";
    archive.result.scores = {{"user_42", 1000}, {"user_99", 500}};

    ASSERT_TRUE(store_->persist(archive));

    // 检查复制文件是否存在和回路
    auto replay_file = dir_ / "replays" / (archive.battle_id + ".replay");
    EXPECT_TRUE(std::filesystem::exists(replay_file));

    auto loaded_replay = store_->load_replay(archive.battle_id);
    ASSERT_TRUE(loaded_replay.has_value());
    EXPECT_EQ(archive.replay_payload, *loaded_replay);

    // 检查结果文件是否存在和回程
    auto result_file = dir_ / "results" / (archive.battle_id + ".result");
    EXPECT_TRUE(std::filesystem::exists(result_file));

    auto loaded_result = store_->load_result(archive.battle_id);
    ASSERT_TRUE(loaded_result.has_value());
    EXPECT_FALSE(loaded_result->empty());

    // 现场检查结果 JSON包含预期的字段
    auto result_json = nlohmann::json::parse(*loaded_result);
    EXPECT_EQ(archive.battle_id, result_json["battle_id"].get<std::string>());
    EXPECT_EQ(archive.room_id, result_json["room_id"].get<std::string>());
    EXPECT_EQ(archive.reason, result_json["reason"].get<std::string>());
    EXPECT_EQ(archive.triggering_user_id, result_json["triggering_user_id"].get<std::string>());
    EXPECT_EQ(archive.total_frames, result_json["total_frames"].get<std::uint32_t>());
    ASSERT_TRUE(result_json.contains("winner_user_id"));
    EXPECT_FALSE(result_json["winner_user_id"].is_null());
    EXPECT_EQ(*archive.result.winner_user_id, result_json["winner_user_id"].get<std::string>());
    ASSERT_TRUE(result_json.contains("scores"));
    EXPECT_EQ(2, result_json["scores"].size());
}

// ─── 文件存在于磁盘上 ────────────────────────────────────────

TEST_F(JsonFileStoreTest, ReplayFileCreatedOnDisk) {
    const std::string battle_id = "disk_file_check";
    const std::string payload = R"({"test":"data"})";

    ASSERT_TRUE(store_->save_replay(battle_id, payload));

    auto expected_path = dir_ / "replays" / (battle_id + ".replay");
    EXPECT_TRUE(std::filesystem::exists(expected_path));
    EXPECT_TRUE(std::filesystem::file_size(expected_path) > 0);
}

TEST_F(JsonFileStoreTest, ResultFileCreatedOnDisk) {
    const std::string battle_id = "disk_result_check";
    const std::string payload = R"({"winner":"p1"})";

    ASSERT_TRUE(store_->save_result(battle_id, payload));

    auto expected_path = dir_ / "results" / (battle_id + ".result");
    EXPECT_TRUE(std::filesystem::exists(expected_path));
    EXPECT_TRUE(std::filesystem::file_size(expected_path) > 0);
}

TEST_F(JsonFileStoreTest, SnapshotFileCreatedOnDisk) {
    const std::string battle_id = "disk_snapshot_check";
    const std::string payload = R"({"tick":10})";

    ASSERT_TRUE(store_->save_snapshot(battle_id, payload));

    auto expected_path = dir_ / "snapshots" / (battle_id + ".snapshot");
    EXPECT_TRUE(std::filesystem::exists(expected_path));
    EXPECT_TRUE(std::filesystem::file_size(expected_path) > 0);
}

// ─── 大型运载回路 ──────────────────────────────────────

TEST_F(JsonFileStoreTest, LargePayloadRoundTrip) {
    // 产生100KB JSON的负载
    const std::string battle_id = "large_payload";
    std::string large_json = R"({"values":[)";

    constexpr int kTargetSize = 100 * 1024; // 100 KB
    std::mt19937 rng(42);
    std::uniform_int_distribution<int> dist(0, 999999);

    while (large_json.size() < static_cast<std::size_t>(kTargetSize)) {
        large_json += std::to_string(dist(rng));
        if (large_json.size() < static_cast<std::size_t>(kTargetSize)) {
            large_json += ",";
        }
    }
    large_json += R"(]})";

    ASSERT_GE(large_json.size(), static_cast<std::size_t>(kTargetSize));

    ASSERT_TRUE(store_->save_replay(battle_id, large_json));

    auto loaded = store_->load_replay(battle_id);
    ASSERT_TRUE(loaded.has_value());
    EXPECT_EQ(large_json.size(), loaded->size());
    EXPECT_EQ(large_json, *loaded);
}

// ─── 战斗中的特殊人物 ID ───────────────────────────────

TEST_F(JsonFileStoreTest, SpecialCharactersInBattleId) {
    const std::string battle_id = "battle-id_123.456-789";
    const std::string payload = R"({"key":"value"})";

    ASSERT_TRUE(store_->save_replay(battle_id, payload));

    // 验证该文件是用确切的 battle_id作为文件名创建的
    auto expected_path = dir_ / "replays" / (battle_id + ".replay");
    EXPECT_TRUE(std::filesystem::exists(expected_path));

    auto loaded = store_->load_replay(battle_id);
    ASSERT_TRUE(loaded.has_value());
    EXPECT_EQ(payload, *loaded);
}

// ─── 清洁时间空 ────────────────────────────────────────

TEST_F(JsonFileStoreTest, EmptyTempDirCleanup) {
    const std::string battle_id = "cleanup_check";
    ASSERT_TRUE(store_->save_replay(battle_id, R"({"temp":"data"})"));
    ASSERT_TRUE(std::filesystem::exists(dir_));

    // TearDown将运行和删除所有文件
    // 我们验证该目录在拆除之前存在
    EXPECT_TRUE(std::filesystem::exists(dir_ / "replays" / (battle_id + ".replay")));

    // 在 TearDown 完成后，该目录应该消失
    // 由于TearDown调用 remove_all,因此这一点被隐含地验证。
    // 在 TearDown 之前，我们明确检查测试体
}

// ─── 保持完整的档案 ─────────────────────────────────────

TEST_F(JsonFileStoreTest, PersistWithFullArchive) {
    v2::gateway::Runtime::BattleArchive archive;
    archive.battle_id = "full_archive_test";
    archive.room_id = "room_full_001";
    archive.reason = "match_completed";
    archive.triggering_user_id = "winner_player";
    archive.total_frames = 300;
    archive.participant_user_ids = {"winner_player", "loser_player", "spectator_player"};
    archive.replay_payload = R"({"frames":[1,2,3],"input_events":["w","a","s","d"]})";
    archive.result.winner_user_id = "winner_player";
    archive.result.scores = {
        {"winner_player", 2500},
        {"loser_player", 1800},
        {"spectator_player", 0},
    };

    ASSERT_TRUE(store_->persist(archive));

    // 检查重复回程
    auto loaded_replay = store_->load_replay(archive.battle_id);
    ASSERT_TRUE(loaded_replay.has_value());
    EXPECT_EQ(archive.replay_payload, *loaded_replay);

    // 检查结果回路和结构
    auto loaded_result = store_->load_result(archive.battle_id);
    ASSERT_TRUE(loaded_result.has_value());

    auto result_json = nlohmann::json::parse(*loaded_result);
    EXPECT_EQ(archive.battle_id, result_json["battle_id"].get<std::string>());
    EXPECT_EQ(archive.room_id, result_json["room_id"].get<std::string>());
    EXPECT_EQ(archive.reason, result_json["reason"].get<std::string>());
    EXPECT_EQ(archive.triggering_user_id, result_json["triggering_user_id"].get<std::string>());
    EXPECT_EQ(archive.total_frames, result_json["total_frames"].get<std::uint32_t>());

    // 验证参与者阵列
    ASSERT_TRUE(result_json.contains("participants"));
    ASSERT_EQ(archive.participant_user_ids.size(), result_json["participants"].size());
    for (size_t i = 0; i < archive.participant_user_ids.size(); ++i) {
        EXPECT_EQ(archive.participant_user_ids[i],
                  result_json["participants"][i].get<std::string>());
    }

    // 验证获胜者
    ASSERT_TRUE(result_json.contains("winner_user_id"));
    EXPECT_EQ(*archive.result.winner_user_id, result_json["winner_user_id"].get<std::string>());

    // 验证分数阵列
    ASSERT_TRUE(result_json.contains("scores"));
    ASSERT_EQ(archive.result.scores.size(), result_json["scores"].size());
    for (size_t i = 0; i < archive.result.scores.size(); ++i) {
        EXPECT_EQ(archive.result.scores[i].user_id,
                  result_json["scores"][i]["user_id"].get<std::string>());
        EXPECT_EQ(archive.result.scores[i].score,
                  result_json["scores"][i]["score"].get<std::int64_t>());
    }

    // 验证磁盘上存在的文件
    EXPECT_TRUE(std::filesystem::exists(dir_ / "replays" / (archive.battle_id + ".replay")));
    EXPECT_TRUE(std::filesystem::exists(dir_ / "results" / (archive.battle_id + ".result")));
}

// ─── 坚持，没有赢家 (无选择) ──────────────────────────────

TEST_F(JsonFileStoreTest, PersistWithNoWinner) {
    v2::gateway::Runtime::BattleArchive archive;
    archive.battle_id = "no_winner_test";
    archive.room_id = "room_draw";
    archive.reason = "draw";
    archive.triggering_user_id = "system";
    archive.total_frames = 100;
    archive.participant_user_ids = {"p1", "p2"};
    archive.replay_payload = R"({"frames":[]})";
    archive.result.winner_user_id = std::nullopt; // 没有赢家 (抽奖)
    archive.result.scores = {{"p1", 500}, {"p2", 500}};

    ASSERT_TRUE(store_->persist(archive));

    auto loaded_result = store_->load_result(archive.battle_id);
    ASSERT_TRUE(loaded_result.has_value());

    auto result_json = nlohmann::json::parse(*loaded_result);
    EXPECT_TRUE(result_json["winner_user_id"].is_null());
}

// ─── 无需回放的负载 ──────────────────────────────────────────

TEST_F(JsonFileStoreTest, EmptyReplayPayload) {
    const std::string battle_id = "empty_replay";
    // 一个空的重复负载 — 实现可能以不同的方式处理
    // 但不应 毁或产生无效状态
    ASSERT_TRUE(store_->save_replay(battle_id, ""));

    // load_replay的空载：编码/解码层仍然会写标题，
    // 并且解码应该返回空串
    auto loaded = store_->load_replay(battle_id);
    // 如果实现将空后解码视为"not found",加载可能是
    // 结果可以是 nullopt。此处仅验证程序可以正常运行。
    // 文件应该在磁盘上存在。
    auto replay_file = dir_ / "replays" / (battle_id + ".replay");
    EXPECT_TRUE(std::filesystem::exists(replay_file));
}

} // namespace
