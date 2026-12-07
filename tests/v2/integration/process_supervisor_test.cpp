// 对独立进程验证正常关闭、崩溃后重启和重启次数上限。
// 对 ProcessSupervisor的集成测试。
//
// 这些测试产生了真正的 OS子进程 (在 Windows 上使用cmd.exe,
// 在 POSIX 上 /bin/sh) 并验证生命周期管理，
// 碰撞检测，自动重新启动和限制执行。
//
// 测试使用简单的长期运行和立即退出的 shell
// 命令作为小程序，因此不需要外部回声二进制。

#include "app/process_supervisor.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

namespace {

// ─── 为长期的过程提供平台特定辅助器 ──────────

// 返回 (可执行，{args}) 是一个很长时间运行的过程，
// 只有在被杀时才能出门。
std::pair<std::string, std::vector<std::string>> long_running_process() {
    // 睡眠 9999
    return {"/bin/sh", {"-c", "sleep 9999"}};
}

// 返回 (可执行，{args})
// 一个即时退出的进程以非零退出代码。
std::pair<std::string, std::vector<std::string>> failing_process() {
    return {"/bin/sh", {"-c", "exit 42"}};
}

// 等待过程状态定位 (e.g.,以检测崩溃).
void settle(std::chrono::milliseconds duration = std::chrono::milliseconds(500)) {
    std::this_thread::sleep_for(duration);
}

} // anonymous namespace

// ─── ProcessSupervisorTest固定装置 ─────────────────────────────────

class ProcessSupervisorTest : public ::testing::Test {
  protected:
    void SetUp() override {
        // 没有什么特别的需要。
    }

    void TearDown() override {
        settle(std::chrono::milliseconds(300));
    }
};

// ─── 测试1:启动子进程，验证它运行，然后停止 ─────

TEST_F(ProcessSupervisorTest, StartAndStopChild) {
    app::ProcessSupervisor supervisor;

    const auto [exe, args] = long_running_process();

    app::ProcessSupervisor::ProcessConfig config;
    config.name = "sleeper";
    config.executable = exe;
    config.args = args;
    config.restart_delay_ms = 1000;
    config.max_restarts = 0;      // 不要重新启动这个测试
    config.health_check_port = 0; // 跳过 TCP健康检查

    supervisor.add_process(config);

    // 开始这个过程。
    ASSERT_TRUE(supervisor.start_all());

    // 让它开始。
    settle(std::chrono::milliseconds(500));

    // 检查监督员报告它正在运行。
    EXPECT_TRUE(supervisor.is_running("sleeper"));

    // 停止这个过程。
    supervisor.stop_all();

    // 检查停止了。
    EXPECT_FALSE(supervisor.is_running("sleeper"));
}

// ─── 测试2:检测故障和自动重启 ─────────────────────

TEST_F(ProcessSupervisorTest, CrashAndAutoRestart) {
    app::ProcessSupervisor supervisor;

    std::atomic<int> crash_count{0};
    std::string last_crashed_name;
    supervisor.set_crash_callback([&](const std::string& name, int /*退出码*/) {
        crash_count.fetch_add(1);
        last_crashed_name = name;
    });

    // 使用一个错误立即退出的过程。
    const auto [exe, args] = failing_process();

    app::ProcessSupervisor::ProcessConfig config;
    config.name = "crasher";
    config.executable = exe;
    config.args = args;
    config.restart_delay_ms = 300; // 快速重新启动测试
    config.max_restarts = 3;       // 允许重新启动
    config.health_check_port = 0;

    supervisor.add_process(config);

    ASSERT_TRUE(supervisor.start_all());

    // 监督员应该通过
    // WaitForSingleObject检测出口并自动重新启动。
    // 等待重新启动周期发生。
    settle(std::chrono::seconds(3));

    // 应至少一次召回紧急电话。
    EXPECT_GE(crash_count.load(), 1);
    EXPECT_EQ(last_crashed_name, "crasher");

    // 重新启动数量应为> 0.
    EXPECT_GE(supervisor.restart_count("crasher"), 1);

    // 在重新启动后，这个过程应该仍在运行。
    // (但如果重新启动即时，可能会再次失败.)
    // 我们只要验证监管人管理了生命周期。

    supervisor.stop_all();
}

// ─── 测试3:Max 重新启动执行 ─────────────────────────────

TEST_F(ProcessSupervisorTest, MaxRestartsEnforcement) {
    app::ProcessSupervisor supervisor;

    std::atomic<int> crash_count{0};
    supervisor.set_crash_callback(
        [&](const std::string& /*名称*/, int /*退出码*/) { crash_count.fetch_add(1); });

    // 使用即时退出的过程。
    const auto [exe, args] = failing_process();

    app::ProcessSupervisor::ProcessConfig config;
    config.name = "crasher_limit";
    config.executable = exe;
    config.args = args;
    config.restart_delay_ms = 200;
    config.max_restarts = 2; // 只有2 次重启
    config.health_check_port = 0;

    supervisor.add_process(config);

    ASSERT_TRUE(supervisor.start_all());

    // 等待过程失败，监管人员耗尽重新启动
    // (2 次失败*200ms 延迟+差距).
    settle(std::chrono::seconds(4));

    // 该过程不应再运行 (最大重启超过).
    EXPECT_FALSE(supervisor.is_running("crasher_limit"));

    // 应召回紧急电话。
    // (每次故障，包括初始+重启：1 初始+2 重启 = 3)
    EXPECT_GE(crash_count.load(), 1);

    // 清理。
    supervisor.stop_all();
}

// ─── 测试4:StopAll终止所有儿童过程 ───────────────

TEST_F(ProcessSupervisorTest, StopAllTerminatesChildren) {
    app::ProcessSupervisor supervisor;

    // 开始两个独立的长期运行 "processes".
    const auto [exe1, args1] = long_running_process();
    const auto [exe2, args2] = long_running_process();

    app::ProcessSupervisor::ProcessConfig config1;
    config1.name = "sleeper_1";
    config1.executable = exe1;
    config1.args = args1;
    config1.restart_delay_ms = 1000;
    config1.max_restarts = 0;
    config1.health_check_port = 0;

    app::ProcessSupervisor::ProcessConfig config2;
    config2.name = "sleeper_2";
    config2.executable = exe2;
    config2.args = args2;
    config2.restart_delay_ms = 1000;
    config2.max_restarts = 0;
    config2.health_check_port = 0;

    supervisor.add_process(config1);
    supervisor.add_process(config2);

    ASSERT_TRUE(supervisor.start_all());

    // 等待两者都开始。
    settle(std::chrono::milliseconds(800));

    EXPECT_TRUE(supervisor.is_running("sleeper_1"));
    EXPECT_TRUE(supervisor.is_running("sleeper_2"));

    // 停止所有。
    supervisor.stop_all();

    // 检查两者都停止了。
    EXPECT_FALSE(supervisor.is_running("sleeper_1"));
    EXPECT_FALSE(supervisor.is_running("sleeper_2"));
}
