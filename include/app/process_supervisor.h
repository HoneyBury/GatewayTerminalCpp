// 监督器持有子进程状态，负责健康探测、重启和停止。
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <sys/types.h>
#include <thread>
#include <unordered_map>
#include <vector>

// ProcessSupervisor — 在POSIX系统上管理子进程生命周期。
//
// 通过 fork 和 exec 启动子进程并持续监控。
// 子进程崩溃时在配置的次数上限内自动重启。
// 支持 TCP 端口健康检查、优雅停机和崩溃回调。

namespace app {

class ProcessSupervisor {
  public:
    struct ProcessConfig {
        std::string name;                              // 人能读取的过程名称
        std::string executable;                        // 执行式的路径
        std::vector<std::string> args;                 // 命令行参数
        int restart_delay_ms = 3000;                   // 事故后重新启动前延迟
        int max_restarts = 5;                          // 最长连续重启 (0 = 无限)
        std::chrono::seconds health_check_timeout{10}; // TCP连接健康检查超时
        std::uint16_t health_check_port = 0;           // TCP端口到 ping (0 = 跳过健康检查)
    };

    using CrashCallback = std::function<void(const std::string& name, int exit_code)>;

    ProcessSupervisor();
    ~ProcessSupervisor();

    // 禁止复制和移动。
    ProcessSupervisor(const ProcessSupervisor&) = delete;
    ProcessSupervisor& operator=(const ProcessSupervisor&) = delete;

    // 注册进程配置.必须在 start_all () 之前调用。
    void add_process(const ProcessConfig& config);

    // 启动所有注册过程. 如果全部成功启动，则返回 true.
    bool start_all();

    // 优雅地停止所有管理的过程
    // (SIGTERM),然后在休息后强制终止。
    void stop_all();

    // 在所有受管进程 (正常或崩溃) 已回收之前阻止。
    void wait();

    // 停止并重新启动一个特定的过程。
    bool restart_process(const std::string& name);

    // 返回 true 如果已命名的进程正在运行。
    bool is_running(const std::string& name) const;

    // 设置在受管进程崩溃 时调用回调。
    void set_crash_callback(CrashCallback cb);

    // 获取给定的进程重启尝试的数量。
    int restart_count(const std::string& name) const;

  private:
    // 内部过程状态。
    struct ProcessState {
        ProcessConfig config;
        pid_t pid = -1;
        std::atomic<bool> running{false};
        std::atomic<bool> stopping{false};
        int restart_attempts = 0;
        std::thread monitor_thread;
    };

    // 内部健康检查：试图TCP连接到配置的端口。
    static bool health_check(const ProcessConfig& config);

    // 监控单个过程的循环 (在自己的线程中运行).
    void monitor_routine(std::shared_ptr<ProcessState> state);

    // 通过 fork+exec 在 POSIX 上启动进程。
    bool spawn_posix(const ProcessConfig& config, ProcessState& state);

    // 要求一个过程以优雅的方式停止，然后在休息后强迫杀戮。
    void terminate_process(const ProcessConfig& config, ProcessState& state);

    std::vector<std::shared_ptr<ProcessState>> processes_;
    CrashCallback crash_callback_;
    std::atomic<bool> supervisor_stopping_{false};
};

} // namespace app
