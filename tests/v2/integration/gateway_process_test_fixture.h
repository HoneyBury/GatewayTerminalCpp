// 夹具封装子进程和端口分配，使业务用例能共用相同的服务启动方式。
#pragma once

#include "net/client_protocol_ids.h"
#include "net/packet_codec.h"

#include <boost/asio.hpp>

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// ─── 前置声明 ──────────────────────────────────────────
// v2_test名称空间以避免向包含者泄露姓氏
namespace v2_test {

// ─── ProcessGuard ──────────────────────────────────────────────────
// RAII围绕一个原生孩子的过程。
//
// 在施工时，发出一个优雅的关闭信号，
// 在破坏时等到5 秒，然后强迫杀死。
class ProcessGuard {
  public:
    ProcessGuard();

    /// spawn @p 二进制与@p args. 扔什么都没有 — 错误被捕获
    /// 在 `startup_error()` 中，通话者可以无例外检查。
    ProcessGuard(const std::string& binary, const std::vector<std::string>& args);

    ~ProcessGuard() noexcept;

    ProcessGuard(const ProcessGuard&) = delete;
    ProcessGuard& operator=(const ProcessGuard&) = delete;
    ProcessGuard(ProcessGuard&& other) noexcept;
    ProcessGuard& operator=(ProcessGuard&& other) noexcept;

    /// 强迫终止，无力。
    void terminate();
    void kill();
    bool send_signal(int signal) const;
    std::optional<std::uint64_t> resident_kib() const;

    [[nodiscard]] bool is_running() const;
    [[nodiscard]] std::optional<int> exit_code() const;

    [[nodiscard]] bool started() const {
        return started_;
    }
    [[nodiscard]] const std::string& startup_error() const {
        return startup_error_;
    }

  private:
    // 执行文件中定义了过程处理器。
    struct ChildHandle;
    std::unique_ptr<ChildHandle> child_;
    bool started_ = false;
    std::string startup_error_;
};

// ─── ServiceProcess ────────────────────────────────────────────────
struct ServiceProcess {
    std::string service_id;
    std::uint16_t port = 0;
    ProcessGuard process;
};

// ─── TestClient ────────────────────────────────────────────────────
// 简单的 TCP 客户端，
// 它讲述了项目的长度预定包协议.反映backend_routing_test.cpp
// / tcp_gateway_server_smoke_test.cpp 的模式。
class TestClient {
  public:
    TestClient();
    ~TestClient();

    TestClient(const TestClient&) = delete;
    TestClient& operator=(const TestClient&) = delete;
    TestClient(TestClient&&) = delete;
    TestClient& operator=(TestClient&&) = delete;

    void connect(std::uint16_t port);
    void connect(const std::string& host, std::uint16_t port);
    void close();

    void send(std::uint16_t message_id, std::uint32_t request_id, const std::string& body);

    /// 阻碍阅读 (没有时间休息).
    [[nodiscard]] net::packet::DecodedPacket read();

    /// 通过毫秒的时间隔，阻止阅读。
    /// 在时间休息时投放std::runtime_error.
    [[nodiscard]] net::packet::DecodedPacket read(std::chrono::milliseconds timeout);

    /// 发送+封锁阅读。
    [[nodiscard]] net::packet::DecodedPacket
    exchange(std::uint16_t message_id, std::uint32_t request_id, const std::string& body);

    /// 随着时间休息，发送+封锁阅读。
    [[nodiscard]] net::packet::DecodedPacket exchange(std::uint16_t message_id,
                                                      std::uint32_t request_id,
                                                      const std::string& body,
                                                      std::chrono::milliseconds timeout);

    /// 循环阅读，直到一个包含@p message_id的包到达 (没有截止时间).
    [[nodiscard]] net::packet::DecodedPacket expect_message(std::uint16_t message_id);

    /// 循环阅读，直到一个包含@p
    /// message_id的包到达，总体时间暂停。
    [[nodiscard]] net::packet::DecodedPacket expect_message(std::uint16_t message_id,
                                                            std::chrono::milliseconds timeout);

  private:
    boost::asio::io_context io_context_;
    boost::asio::ip::tcp::socket socket_;
};

// ─── 多进程测试夹具 MultiProcessFixture ────────────────────────────
// GoogleTest 夹具，以独立操作系统进程运行 v2 服务。
//
// 在 TEST_F 中使用的示例
//   TEST_F(MultiProcessFixture, MyTest) {
//       SKIP_IF_V2_RUNTIME_UNAVAILABLE(*this);
//       auto client = make_client();
//       // ……测试逻辑……
//   }
class MultiProcessFixture : public ::testing::Test {
  public:
    static constexpr std::chrono::milliseconds kServiceStartTimeout{15'000};
    static constexpr std::chrono::milliseconds kServicePollInterval{100};

  protected:
    void SetUp() override;
    void TearDown() override;

    /// SDK流量也需要结合。
    /// 在任何失败时返回false;在
    /// `startup_error()` 中存储人类可读的错误。
    [[nodiscard]] bool start_all(bool with_matchmaking = false);

    /// 停止所有服务 (反转命令).
    void stop_all();

    /// 停止一个名字的服务。
    void stop_service(const std::string& service_id);

    /// (重启一个单一的名称服务。
    [[nodiscard]] bool start_service(const std::string& service_id);

    /// 创建一个已经连接到门口端口的 TestClient.
    std::unique_ptr<TestClient> make_client();

    /// 人类可读的启动错误，设置为 start_all / start_service.
    [[nodiscard]] const std::string& startup_error() const {
        return startup_error_;
    }

    /// 在@p 端口上，等到 TCP连接成功，或者@p 截止时间过去了。
    static bool wait_for_port(std::uint16_t port,
                              std::chrono::milliseconds timeout = kServiceStartTimeout);

    // 从 CMake编译定义中解决的二进制路径辅助器。
    static std::string gateway_binary();
    static std::string login_binary();
    static std::string room_binary();
    static std::string battle_binary();
    static std::string matchmaking_binary();
    static std::string leaderboard_binary();
    static std::string runtime_binary(const std::string& build_binary);
    std::uint16_t reserve_fixture_port();

    ServiceProcess* find_service(const std::string& service_id);
    const ServiceProcess* find_service(const std::string& service_id) const;

    std::vector<ServiceProcess> services_;
    std::string startup_error_;
    bool all_started_ = false;
    std::uint16_t gateway_port_ = 0;
    std::uint16_t gateway_http_port_ = 0;
    std::uint16_t login_port_ = 0;
    std::uint16_t room_port_ = 0;
    std::uint16_t battle_port_ = 0;
    std::uint16_t matchmaking_port_ = 0;
    std::uint16_t leaderboard_port_ = 0;

  private:
    std::set<std::uint16_t> fixture_ports_;
};

} // namespace v2_test

// ─── SKIP宏 ────────────────────────────────────────────────────
// 在每一个 TEST_F (MultiProcessFixture,...)
// 需要真正的 OS 过程的顶部放下。
#define SKIP_IF_V2_RUNTIME_UNAVAILABLE(fixture)                                                    \
    do {                                                                                           \
        if (!(fixture).start_all()) {                                                              \
            GTEST_SKIP() << "v2 runtime unavailable: " << (fixture).startup_error();               \
        }                                                                                          \
    } while (false)
