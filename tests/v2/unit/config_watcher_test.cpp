// 用临时配置文件验证变更通知、无变化和停止后的回调行为。
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <thread>

#include "v2/config/polling_config_file_watcher.h"

class V2ConfigWatcherTest : public ::testing::Test {
  protected:
    void SetUp() override {
        static std::mt19937 rng{std::random_device{}()};
        auto suffix = std::to_string(std::uniform_int_distribution<int>(1, 999999)(rng));
        temp_dir_ = std::filesystem::temp_directory_path() / ("v2_config_watcher_test_" + suffix);
        std::filesystem::create_directories(temp_dir_);
        config_path_ = temp_dir_ / "test.json";
    }

    void TearDown() override {
        std::filesystem::remove_all(temp_dir_);
    }

    void write_json(const std::string& content) {
        std::ofstream file(config_path_);
        file << content;
        file.close();
    }

    void touch_file() {
        write_json("{\"value\": 0}");
    }

    std::filesystem::path temp_dir_;
    std::filesystem::path config_path_;
};

// ─── 关于文件更改的回调火灾 ──────────────────────────────────

TEST_F(V2ConfigWatcherTest, CallbackFiresOnFileChange) {
    touch_file();
    std::atomic<int> call_count{0};

    {
        v2::config::ConfigWatcher watcher(config_path_, [&]() { ++call_count; });
        watcher.start(std::chrono::milliseconds(50));

        // 等待初步调查以捕获基线
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        // 确保1s+自首创文件以来已经过去了 (APFS1s 时间标签细分性)
        std::this_thread::sleep_for(std::chrono::seconds(1));

        // 修改文件
        write_json("{\"value\": 1}");

        // 等待观察员发现变化
        for (int i = 0; i < 50 && call_count.load() < 1; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }

    EXPECT_GE(call_count.load(), 1);
}

// ─── 文件未变时，没有回调。 ───────────────────────

TEST_F(V2ConfigWatcherTest, NoCallbackWhenFileUnchanged) {
    touch_file();
    std::atomic<int> call_count{0};

    {
        v2::config::ConfigWatcher watcher(config_path_, [&]() { ++call_count; });
        watcher.start(std::chrono::milliseconds(50));

        // 让几个投票周期过去了
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }

    EXPECT_EQ(call_count.load(), 0);
}

// ─── 停止防止进一步的回调 ────────────────────────────────

TEST_F(V2ConfigWatcherTest, StopPreventsFurtherCallbacks) {
    touch_file();
    std::atomic<int> call_count{0};

    v2::config::ConfigWatcher watcher(config_path_, [&]() { ++call_count; });
    watcher.start(std::chrono::milliseconds(50));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    watcher.stop();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    write_json("{\"value\": 2}");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    EXPECT_EQ(call_count.load(), 0);
}

// ─── 破坏监视者会干净地阻止它。 ────────────────────────────

TEST_F(V2ConfigWatcherTest, DestroyStopsCleanly) {
    touch_file();
    {
        v2::config::ConfigWatcher watcher(config_path_, []() {});
        watcher.start();
    }
    // 没有碰撞，没有挂 — 破坏阻止了线程
    SUCCEED();
}

// ─── 启动时配置文件缺失也能继续运行 ─────────────────────────

TEST_F(V2ConfigWatcherTest, MissingFileDoesNotCrash) {
    // 不创建 config_path — 没有touch_file ()
    v2::config::ConfigWatcher watcher(config_path_, []() {});
    watcher.start(std::chrono::milliseconds(50));
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    // 当文件无法读取时，回调默无声跳转。
    SUCCEED();
}

// ─── 停止没有启动是安全的。 ─────────────────────────────────

TEST_F(V2ConfigWatcherTest, StopWithoutStartIsSafeNoOp) {
    touch_file();
    v2::config::ConfigWatcher watcher(config_path_, []() {});
    watcher.stop(); // 不应该崩溃 或悬挂
    SUCCEED();
}

// ─── 双起点是安全的 ─────────────────────────────────────────────

TEST_F(V2ConfigWatcherTest, DoubleStartIsSafe) {
    touch_file();
    std::atomic<int> call_count{0};
    v2::config::ConfigWatcher watcher(config_path_, [&]() { ++call_count; });
    watcher.start(std::chrono::milliseconds(50));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    watcher.start(std::chrono::milliseconds(50)); // 第二次开始
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    write_json("{\"value\": 3}");
    for (int i = 0; i < 50 && call_count.load() < 1; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    EXPECT_GE(call_count.load(), 1);
}

// ─── 在单次投票间隔内发生快速文件变化 ───────────────────

TEST_F(V2ConfigWatcherTest, RapidFileChangesDetected) {
    touch_file();
    std::atomic<int> call_count{0};

    v2::config::ConfigWatcher watcher(config_path_, [&]() { ++call_count; });
    // 使用更长的轮询间隔，以便我们可以在一个周期内合并多个写
    watcher.start(std::chrono::milliseconds(800));

    // 首先写
    write_json("{\"value\": 10}");
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    // 在选举火灾之前，第二次写
    write_json("{\"value\": 20}");
    std::this_thread::sleep_for(std::chrono::milliseconds(900));

    // 必须检测到至少一个变化 (last_write_time更新)
    EXPECT_GE(call_count.load(), 1);
}
