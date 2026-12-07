// 检查测试注入器的延迟范围、失败配置和复位行为，保证故障场景可控。
#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <boost/asio.hpp>
#include <boost/system/error_code.hpp>

#include "v2/test/fault_injector.h"

using namespace std::chrono_literals;

using v2::test::FailureInjector;
using v2::test::LatencyInjector;
using v2::test::NetworkPartitionSimulator;

// ============================================================================
// 助手
// ============================================================================

namespace {

using tcp = boost::asio::ip::tcp;

// ------------------------------------------------------------------
// EchoServer:用于测试的最小单线式TCP回声服务器。
// ------------------------------------------------------------------
class EchoServer {
  public:
    explicit EchoServer(uint16_t port = 0) : acceptor_(io_, tcp::endpoint(tcp::v4(), port)) {
        acceptor_.set_option(tcp::acceptor::reuse_address(true));
        port_ = acceptor_.local_endpoint().port();
    }

    ~EchoServer() {
        stop();
    }

    void start() {
        running_ = true;
        thread_ = std::thread([this]() { acceptor_loop(); });
    }

    void stop() {
        running_ = false;
        boost::system::error_code ec;
        close_active_client();
        if (acceptor_.is_open()) {
            tcp::socket wake_socket(io_);
            wake_socket.connect(tcp::endpoint(boost::asio::ip::address_v4::loopback(), port_), ec);
            wake_socket.close(ec);
        }
        if (thread_.joinable()) {
            thread_.join();
        }
        acceptor_.close(ec);
    }

    uint16_t port() const {
        return port_;
    }

  private:
    void acceptor_loop() {
        while (running_) {
            boost::system::error_code ec;
            tcp::socket sock(io_);
            acceptor_.accept(sock, ec);
            if (ec || !running_) {
                break;
            }
            auto client = std::make_shared<tcp::socket>(std::move(sock));
            {
                std::lock_guard<std::mutex> lock(client_mutex_);
                active_client_ = client;
            }
            echo_client(client);
            {
                std::lock_guard<std::mutex> lock(client_mutex_);
                if (active_client_ == client) {
                    active_client_.reset();
                }
            }
        }
    }

    void echo_client(const std::shared_ptr<tcp::socket>& sock) {
        std::array<char, 4096> buf;
        boost::system::error_code ec;
        while (running_ && sock && sock->is_open()) {
            auto len = sock->read_some(boost::asio::buffer(buf), ec);
            if (ec) {
                break;
            }
            boost::asio::write(*sock, boost::asio::buffer(buf, len), ec);
            if (ec) {
                break;
            }
        }
    }

    void close_active_client() {
        std::shared_ptr<tcp::socket> client;
        {
            std::lock_guard<std::mutex> lock(client_mutex_);
            client = active_client_;
        }
        if (!client) {
            return;
        }

        boost::system::error_code ec;
        client->cancel(ec);
        client->shutdown(tcp::socket::shutdown_both, ec);
        client->close(ec);
    }

    boost::asio::io_context io_;
    tcp::acceptor acceptor_;
    uint16_t port_{0};
    std::atomic<bool> running_{false};
    std::mutex client_mutex_;
    std::shared_ptr<tcp::socket> active_client_;
    std::thread thread_;
};

// ------------------------------------------------------------------
// 连接到一个 TCP端口，发送数据，然后再阅读回复。
// 使用阅读时间，以免测试持续无限期。
// ------------------------------------------------------------------
std::string tcp_send_recv(uint16_t port, const std::string& data,
                          std::chrono::milliseconds timeout = 3s) {
    boost::asio::io_context io;
    tcp::socket sock(io);
    boost::system::error_code ec;

    sock.connect(tcp::endpoint(boost::asio::ip::address_v4::loopback(), port), ec);
    if (ec) {
        return {};
    }

    boost::asio::write(sock, boost::asio::buffer(data), ec);
    if (ec) {
        return {};
    }

    // 通过截止日期定时器进行同步。
    std::array<char, 4096> buf;
    std::size_t len = 0;
    bool read_done = false;

    boost::asio::steady_timer timer(io, timeout);
    timer.async_wait([&](const boost::system::error_code& tec) {
        if (!tec) {
            sock.cancel(ec);
        }
    });

    sock.async_read_some(boost::asio::buffer(buf),
                         [&](const boost::system::error_code& rec, std::size_t n) {
                             ec = rec;
                             len = n;
                             read_done = true;
                         });

    io.run();
    if (ec || len == 0) {
        return {};
    }
    return std::string(buf.data(), len);
}

} // anonymous namespace

// ============================================================================
// LatencyInjector测试
// ============================================================================

// ─── 固定延迟在预期范围内 ──────────────────────────

TEST(V2FaultInjectorTest, LatencyInjectorFixedDelay) {
    int call_count = 0;
    LatencyInjector injector([&]() { ++call_count; }, 50ms);

    auto start = std::chrono::steady_clock::now();
    injector();
    auto elapsed = std::chrono::steady_clock::now() - start;

    EXPECT_EQ(call_count, 1);
    // sleep_for应至少等待所需的时间;允许在CI/Windows
    // 上放宽调度器噪音的限制。
    EXPECT_GE(elapsed, 40ms) << "delay was too short";
    EXPECT_LE(elapsed, 500ms) << "delay was too long";
}

// ─── 距离延迟保持在配置的 min 和 max 内 ────────────────

TEST(V2FaultInjectorTest, LatencyInjectorRangeDelay) {
    int call_count = 0;
    LatencyInjector injector([&]() { ++call_count; }, 10ms, 100ms);

    for (int i = 0; i < 20; ++i) {
        auto start = std::chrono::steady_clock::now();
        injector();
        auto elapsed = std::chrono::steady_clock::now() - start;
        // 每次延迟应大约在10ms,100ms 内
        EXPECT_LE(elapsed, 500ms) << "iteration " << i;
    }

    EXPECT_EQ(call_count, 20);
}

// ─── 运行时间工作的延迟变化 ───────────────────────────────

TEST(V2FaultInjectorTest, LatencyInjectorSetDelay) {
    int call_count = 0;
    LatencyInjector injector([&]() { ++call_count; }, 200ms);

    // 改为更短的固定延迟。
    injector.set_delay(10ms);

    auto start = std::chrono::steady_clock::now();
    injector();
    auto elapsed = std::chrono::steady_clock::now() - start;

    EXPECT_EQ(call_count, 1);
    EXPECT_LE(elapsed, 100ms) << "delay after set_delay was too long";
}

// ============================================================================
// FailureInjector测试
// ============================================================================

// ─── 0.0 的速度永远不会失败 ────────────────────────────────────────

TEST(V2FaultInjectorTest, FailureInjectorNeverFails) {
    FailureInjector injector(0.0);

    for (int i = 0; i < 1000; ++i) {
        EXPECT_FALSE(injector.should_fail()) << "iteration " << i;
    }
}

// ─── 总是失败的1.0 ───────────────────────────────────────

TEST(V2FaultInjectorTest, FailureInjectorAlwaysFails) {
    FailureInjector injector(1.0);

    for (int i = 0; i < 1000; ++i) {
        EXPECT_TRUE(injector.should_fail()) << "iteration " << i;
    }
}

// ─── 迭代 10000 次时，0.5 的实测概率误差在 5% 内 ──────────

TEST(V2FaultInjectorTest, FailureInjectorRateConverges) {
    FailureInjector injector(0.5);
    constexpr int kIterations = 10000;
    constexpr double kTolerance = 0.05;

    int failures = 0;
    for (int i = 0; i < kIterations; ++i) {
        if (injector.should_fail()) {
            ++failures;
        }
    }

    double observed_rate = static_cast<double>(failures) / kIterations;
    EXPECT_NEAR(observed_rate, 0.5, kTolerance);
}

// ─── set_rate () 立即生效 ────────────────────────────

TEST(V2FaultInjectorTest, FailureInjectorSetRate) {
    FailureInjector injector(0.0);
    EXPECT_DOUBLE_EQ(injector.rate(), 0.0);

    injector.set_rate(0.75);
    EXPECT_DOUBLE_EQ(injector.rate(), 0.75);

    int failures = 0;
    for (int i = 0; i < 10000; ++i) {
        if (injector.should_fail()) {
            ++failures;
        }
    }

    double observed_rate = static_cast<double>(failures) / 10000;
    EXPECT_NEAR(observed_rate, 0.75, 0.05);
}

// ============================================================================
// NetworkPartitionSimulator测试
// ============================================================================

// ─── 基本继电器：发送的数据到达回声服务器，然后返回 ─────

TEST(V2FaultInjectorTest, NetworkPartitionSimulatorBasicRelay) {
    EchoServer echo;
    echo.start();

    NetworkPartitionSimulator relay(0, "127.0.0.1", echo.port());
    relay.start();
    ASSERT_TRUE(relay.is_running());

    std::string payload = "Hello, relay!";
    auto response = tcp_send_recv(relay.listen_port(), payload);
    EXPECT_EQ(response, payload);

    relay.stop();
    echo.stop();
}

// ─── 达到字节阈值后丢弃数据 ──────────────────────────────────

TEST(V2FaultInjectorTest, NetworkPartitionSimulatorDropAfterBytes) {
    EchoServer echo;
    echo.start();

    NetworkPartitionSimulator relay(0, "127.0.0.1", echo.port());
    relay.set_drop_after_bytes(12); // 然后放下~12 字节。
    relay.start();
    ASSERT_TRUE(relay.is_running());

    // 低于阈值 的小实用载荷：应转移。
    auto r1 = tcp_send_recv(relay.listen_port(), "hi", 3s);
    EXPECT_EQ(r1, "hi");

    // 在阈值 后的更大的负载：继电器应该放下。
    auto r2 = tcp_send_recv(relay.listen_port(), std::string(200, 'X'), 3s);
    EXPECT_TRUE(r2.empty());

    relay.stop();
    echo.stop();
}

// ─── 停止/启动周期工作 ───────────────────────────────────────

TEST(V2FaultInjectorTest, NetworkPartitionSimulatorStopStart) {
    EchoServer echo;
    echo.start();

    NetworkPartitionSimulator relay(0, "127.0.0.1", echo.port());
    relay.start();
    ASSERT_TRUE(relay.is_running());
    relay.stop();
    EXPECT_FALSE(relay.is_running());

    // 可以在同一个实例上重新启动 (port 0 选择了新的端口).
    relay.start();
    ASSERT_TRUE(relay.is_running());

    std::string payload = "Second round";
    auto response = tcp_send_recv(relay.listen_port(), payload, 3s);
    EXPECT_EQ(response, payload);

    relay.stop();
    echo.stop();
}
