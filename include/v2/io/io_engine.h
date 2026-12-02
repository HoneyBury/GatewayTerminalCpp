// 会话归属 I/O 核心。跨核心任务通过引擎投递，业务代码可按核心指定执行位置。
#pragma once

#include "net/tcp_session.h"
#include "v2/actor/actor_message.h"
#include "v2/io/mailbox.h"

#include <boost/asio.hpp>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace v2::runtime {
class ActorSystem;
}

namespace v2::io {

enum class AcceptPolicy : std::uint8_t {
    kRoundRobin = 0,
    kLeastLoaded,
    kFixed,
};

struct IoListenOptions {
    std::optional<std::uint32_t> fixed_core_id{};
    AcceptPolicy accept_policy = AcceptPolicy::kRoundRobin;
    bool reuse_port = false;
};

struct MailboxMetrics {
    std::uint64_t accepted = 0;
    std::uint64_t rejected_full = 0;
    std::uint64_t rejected_closed = 0;
    std::uint64_t rejected_invalid_core = 0;
};

class IoSession {
  public:
    using PacketMessage = net::Session::PacketMessage;
    using PacketHandler = std::function<void(PacketMessage)>;
    using CloseHandler = std::function<void()>;

    virtual ~IoSession() = default;
    virtual void start() = 0;
    virtual void set_packet_handler(PacketHandler handler) = 0;
    virtual void set_close_handler(CloseHandler handler) = 0;
    virtual void send(std::uint16_t message_id, std::uint32_t request_id, std::int32_t error_code,
                      std::string body, std::uint8_t flags = 0, bool high_priority = false) = 0;
    [[nodiscard]] virtual std::uint32_t owning_core_id() const noexcept = 0;
    virtual void send(const void* data, std::size_t len) = 0;
    virtual void close() = 0;
};

class IoAcceptor {
  public:
    using NativeSessionAcceptHandler = std::function<void(std::shared_ptr<net::Session>)>;

    virtual ~IoAcceptor() = default;
    virtual void async_accept(std::function<void(std::unique_ptr<IoSession>)> on_accept) = 0;
    virtual void async_accept_native(NativeSessionAcceptHandler on_accept) = 0;
    virtual void close() = 0;
    [[nodiscard]] virtual std::uint16_t local_port() const = 0;
    [[nodiscard]] virtual std::uint32_t owning_core_id() const noexcept = 0;
    [[nodiscard]] virtual AcceptPolicy accept_policy() const noexcept = 0;
    [[nodiscard]] virtual bool is_multi_core() const noexcept {
        return false;
    }
};

class IoEngine {
  public:
    virtual ~IoEngine() = default;

    // One io_context per core, each run by a dedicated thread.
    [[nodiscard]] virtual std::uint32_t num_io_cores() const noexcept = 0;

    // Strand-per-core: session dispatched to the core it was accepted on.
    virtual void dispatch_to_core(std::uint32_t core_id, std::function<void()> task) = 0;
    virtual void dispatch_to_all_cores(std::function<void(std::uint32_t core_id)> task) = 0;
    [[nodiscard]] virtual std::optional<std::uint32_t> current_core_id() const noexcept = 0;

    // Listen on address, calling on_accept on the accepting core.
    virtual std::unique_ptr<IoAcceptor> listen(const char* address, std::uint16_t port,
                                               net::SessionOptions session_options = {},
                                               IoListenOptions options = {}) = 0;

    // Run all io_contexts on their dedicated threads.
    virtual void run() = 0;
    virtual void stop() = 0;

    // Session counting for accept policy (kLeastLoaded).
    virtual void register_session(std::uint32_t core_id) = 0;
    virtual void unregister_session(std::uint32_t core_id) = 0;
    [[nodiscard]] virtual std::uint32_t session_count(std::uint32_t core_id) const noexcept = 0;
    [[nodiscard]] virtual std::uint32_t total_session_count() const noexcept = 0;

    // Cross-core actor message mailbox.
    // On failure message is not consumed, allowing the caller to retry or
    // surface backpressure without reconstructing the payload.
    virtual bool post_mailbox(std::uint32_t core_id, v2::actor::Message&& message) = 0;
    [[nodiscard]] virtual std::vector<v2::actor::Message> drain_mailbox(std::uint32_t core_id) = 0;
    [[nodiscard]] virtual MailboxMetrics mailbox_metrics() const noexcept {
        return {};
    }

    // ActorSystem integration for core-affinity message routing.
    virtual void set_actor_system(v2::runtime::ActorSystem* actor_system) = 0;
};

class AsioIoEngine final : public IoEngine {
  public:
    explicit AsioIoEngine(std::uint32_t io_cores = 1);
    ~AsioIoEngine() override;

    [[nodiscard]] std::uint32_t num_io_cores() const noexcept override;
    void dispatch_to_core(std::uint32_t core_id, std::function<void()> task) override;
    void dispatch_to_all_cores(std::function<void(std::uint32_t core_id)> task) override;
    [[nodiscard]] std::optional<std::uint32_t> current_core_id() const noexcept override;
    std::unique_ptr<IoAcceptor> listen(const char* address, std::uint16_t port,
                                       net::SessionOptions session_options = {},
                                       IoListenOptions options = {}) override;
    void run() override;
    void stop() override;

    // Session counting.
    void register_session(std::uint32_t core_id) override;
    void unregister_session(std::uint32_t core_id) override;
    [[nodiscard]] std::uint32_t session_count(std::uint32_t core_id) const noexcept override;
    [[nodiscard]] std::uint32_t total_session_count() const noexcept override;

    // Cross-core mailbox.
    bool post_mailbox(std::uint32_t core_id, v2::actor::Message&& message) override;
    [[nodiscard]] std::vector<v2::actor::Message> drain_mailbox(std::uint32_t core_id) override;
    [[nodiscard]] MailboxMetrics mailbox_metrics() const noexcept override;

    // ActorSystem integration.
    void set_actor_system(v2::runtime::ActorSystem* actor_system) override;

  private:
    struct Core {
        boost::asio::io_context io_context;
        boost::asio::executor_work_guard<boost::asio::io_context::executor_type> work_guard{
            boost::asio::make_work_guard(io_context)};
        MpscQueue<v2::actor::Message> mailbox;
    };

    [[nodiscard]] std::uint32_t pick_core_for_listen(const IoListenOptions& options) noexcept;

    std::vector<std::unique_ptr<Core>> cores_;
    std::vector<std::thread> threads_;
    std::atomic<std::size_t> next_listen_core_{0};
    std::mutex run_mutex_;
    bool running_ = false;
    std::unique_ptr<std::atomic<std::uint32_t>[]> session_counts_;

    std::atomic<std::uint64_t> mailbox_accepted_{0};
    std::atomic<std::uint64_t> mailbox_rejected_full_{0};
    std::atomic<std::uint64_t> mailbox_rejected_closed_{0};
    std::atomic<std::uint64_t> mailbox_rejected_invalid_core_{0};

    v2::runtime::ActorSystem* actor_system_ = nullptr;
};

} // namespace v2::io
