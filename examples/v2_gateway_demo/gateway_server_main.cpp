// 入口将命令行和运行配置转为各后端地址、I/O 核心与管理端口。
#include <atomic>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

#include <fmt/core.h>

#include "app/crash_handler.h"
#include "app/logging.h"
#include "net/client_protocol_ids.h"
#include "v2/gateway/tcp_gateway_server.h"
#ifdef BOOST_BUILD_GRPC
#include "v2/grpc/grpc_gateway_adapter.h"
#endif
#include "v2/gateway/gateway_runtime.h"
#include "v2/gateway/session_adapter.h"
#include "v2/io/io_engine.h"
#include "v2/platform/highres_timer.h"

namespace {

std::size_t read_capacity(const char* name, std::size_t fallback) {
    const auto* raw = std::getenv(name);
    if (!raw || *raw == '\0')
        return fallback;
    const std::string_view value(raw);
    std::size_t capacity = 0;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), capacity);
    if (error != std::errc{} || end != value.data() + value.size() || capacity == 0)
        throw std::invalid_argument(std::string(name) + " must be a positive integer");
    return capacity;
}

std::atomic<bool> g_keep_running{true};

void handle_signal(int) {
    g_keep_running.store(false, std::memory_order_relaxed);
}

void print_exchange(v2::gateway::SessionAdapter& adapter, v2::gateway::ClientEnvelope envelope,
                    const char* label) {
    const auto writes = adapter.handle_incoming(std::move(envelope));
    fmt::print("{}\n", label);
    for (const auto& write : writes) {
        fmt::print("  session={} msg={} req={} err={} body={}\n", write.envelope.session_id,
                   write.envelope.protocol_message_id, write.envelope.request_id,
                   write.envelope.error_code, write.envelope.body);
    }
}

bool is_script_mode(int argc, char* argv[]) {
    return argc > 1 && std::string(argv[1]) == "--script";
}

std::uint32_t parse_io_cores(int argc, char* argv[]) {
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string(argv[i]) == "--io-cores") {
            const auto parsed = std::atoi(argv[i + 1]);
            return parsed > 0 ? static_cast<std::uint32_t>(parsed) : 1U;
        }
    }
    return 1U;
}

std::optional<std::uint32_t> parse_acceptor_core(int argc, char* argv[]) {
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string(argv[i]) == "--acceptor-core") {
            const auto parsed = std::atoi(argv[i + 1]);
            if (parsed >= 0) {
                return static_cast<std::uint32_t>(parsed);
            }
        }
    }
    return std::nullopt;
}

std::optional<std::uint16_t> parse_http_port(int argc, char* argv[]) {
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string(argv[i]) == "--http-port") {
            const auto parsed = std::atoi(argv[i + 1]);
            if (parsed > 0) {
                return static_cast<std::uint16_t>(parsed);
            }
        }
    }
    return std::nullopt;
}

std::uint16_t parse_gateway_port(int argc, char* argv[]) {
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string(argv[i]) == "--port") {
            const auto parsed = std::atoi(argv[i + 1]);
            if (parsed > 0) {
                return static_cast<std::uint16_t>(parsed);
            }
        }
    }
    return 9201;
}

#ifdef BOOST_BUILD_GRPC
std::optional<std::uint16_t> parse_grpc_port(int argc, char* argv[]) {
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string(argv[i]) == "--grpc-port") {
            const auto parsed = std::atoi(argv[i + 1]);
            if (parsed > 0) {
                return static_cast<std::uint16_t>(parsed);
            }
        }
    }
    return std::nullopt;
}

#endif

bool has_flag(int argc, char* argv[], const char* flag) {
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == flag) {
            return true;
        }
    }
    return false;
}

std::optional<v2::gateway::GatewayServiceBridge::BackendConfig>
parse_backend_config(int argc, char* argv[], const char* host_flag, const char* port_flag) {
    std::string host = "127.0.0.1";
    std::uint16_t port = 0;
    bool has_host = false;
    bool has_port = false;

    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string(argv[i]) == host_flag) {
            host = argv[i + 1];
            has_host = true;
        }
        if (std::string(argv[i]) == port_flag) {
            const auto parsed = std::atoi(argv[i + 1]);
            if (parsed > 0) {
                port = static_cast<std::uint16_t>(parsed);
                has_port = true;
            }
        }
    }

    if (has_host || has_port) {
        return v2::gateway::GatewayServiceBridge::BackendConfig{
            .host = host,
            .port = port,
        };
    }
    return std::nullopt;
}

} // namespace

int main(int argc, char* argv[]) {
    [[maybe_unused]] const v2::platform::HighResTimer hi_res_timer;
    app::logging::init("v2_gateway_demo");
    app::crash::install_crash_handler();

    try {
        // Local scripted run remains useful for quick smoke checks without sockets.
        if (is_script_mode(argc, argv)) {
            v2::runtime::ActorSystem actor_system;
            v2::gateway::SessionAdapter adapter(actor_system);
            v2::gateway::Runtime runtime(actor_system, adapter);
            adapter.bind_gateway(runtime.create_gateway_actor());

            fmt::print("v2 gateway demo bootstrap\n");

            print_exchange(adapter,
                           {.session_id = 100,
                            .protocol_message_id = net::protocol::kLoginRequest,
                            .request_id = 1,
                            .body = "owner|token:owner|Owner"},
                           "owner login");
            print_exchange(adapter,
                           {.session_id = 200,
                            .protocol_message_id = net::protocol::kLoginRequest,
                            .request_id = 2,
                            .body = "member|token:member|Member"},
                           "member login");
            print_exchange(adapter,
                           {.session_id = 100,
                            .protocol_message_id = net::protocol::kRoomCreateRequest,
                            .request_id = 3,
                            .body = "room_alpha"},
                           "create room");
            print_exchange(adapter,
                           {.session_id = 200,
                            .protocol_message_id = net::protocol::kRoomJoinRequest,
                            .request_id = 4,
                            .body = "room_alpha"},
                           "join room");
            print_exchange(adapter,
                           {.session_id = 100,
                            .protocol_message_id = net::protocol::kRoomReadyRequest,
                            .request_id = 5,
                            .body = "true"},
                           "owner ready");
            print_exchange(adapter,
                           {.session_id = 200,
                            .protocol_message_id = net::protocol::kRoomReadyRequest,
                            .request_id = 6,
                            .body = "true"},
                           "member ready");
            print_exchange(adapter,
                           {.session_id = 100,
                            .protocol_message_id = net::protocol::kBattleStartRequest,
                            .request_id = 7,
                            .body = "room_alpha"},
                           "battle start");
            print_exchange(adapter,
                           {.session_id = 100,
                            .protocol_message_id = net::protocol::kBattleInputRequest,
                            .request_id = 8,
                            .body = "move:1,2"},
                           "owner battle input");
            print_exchange(adapter,
                           {.session_id = 100,
                            .protocol_message_id = net::protocol::kBattleInputRequest,
                            .request_id = 9,
                            .body = "move:2,2"},
                           "owner battle input 2");
            print_exchange(adapter,
                           {.session_id = 100,
                            .protocol_message_id = net::protocol::kBattleInputRequest,
                            .request_id = 10,
                            .body = "move:3,2"},
                           "owner battle input 3");
            print_exchange(adapter,
                           {.session_id = 100,
                            .protocol_message_id = net::protocol::kBattleStartRequest,
                            .request_id = 11,
                            .body = "room_alpha"},
                           "battle restart after finish");
            print_exchange(adapter,
                           {.session_id = 100,
                            .protocol_message_id = net::protocol::kRoomReadyRequest,
                            .request_id = 12,
                            .body = "true"},
                           "owner ready again");
            print_exchange(adapter,
                           {.session_id = 200,
                            .protocol_message_id = net::protocol::kRoomReadyRequest,
                            .request_id = 13,
                            .body = "true"},
                           "member ready again");
            print_exchange(adapter,
                           {.session_id = 100,
                            .protocol_message_id = net::protocol::kBattleStartRequest,
                            .request_id = 14,
                            .body = "room_alpha"},
                           "battle restart");
            print_exchange(adapter,
                           {.session_id = 100,
                            .protocol_message_id = net::protocol::kBattleInputRequest,
                            .request_id = 15,
                            .body = "finish:surrender"},
                           "owner finish battle");
            return 0;
        }

        const auto io_cores = parse_io_cores(argc, argv);
        const auto gateway_port = parse_gateway_port(argc, argv);
#ifdef BOOST_BUILD_GRPC
        const auto grpc_port = parse_grpc_port(argc, argv);
        const auto enable_grpc = has_flag(argc, argv, "--enable-grpc") || grpc_port.has_value();
#endif
        const auto acceptor_core = parse_acceptor_core(argc, argv);
        const auto http_port = parse_http_port(argc, argv);
        const auto login_backend_config =
            parse_backend_config(argc, argv, "--login-host", "--login-port");
        const auto room_backend_config =
            parse_backend_config(argc, argv, "--room-host", "--room-port");
        const auto battle_backend_config =
            parse_backend_config(argc, argv, "--battle-host", "--battle-port");
        const auto matchmaking_backend_config =
            parse_backend_config(argc, argv, "--matchmaking-host", "--matchmaking-port");
        const auto leaderboard_backend_config =
            parse_backend_config(argc, argv, "--leaderboard-host", "--leaderboard-port");
        std::filesystem::path settlement_directory;
        if (leaderboard_backend_config) {
            const auto* directory = std::getenv("GATEWAY_SETTLEMENT_DIR");
            settlement_directory = directory && *directory
                                       ? std::filesystem::path(directory)
                                       : std::filesystem::path("runtime/gateway") /
                                             std::to_string(gateway_port) / "settlements";
        }
        auto io_engine = std::make_unique<v2::io::AsioIoEngine>(io_cores);
        v2::gateway::DemoServer server(
            gateway_port, {},
            v2::gateway::DemoServerOptions{
                .acceptor_core_id = acceptor_core,
                .http_management_port = http_port,
                .max_connections = std::nullopt,
                .login_backend_config = login_backend_config,
                .room_backend_config = room_backend_config,
                .battle_backend_config = battle_backend_config,
                .matchmaking_backend_config = matchmaking_backend_config,
                .leaderboard_backend_config = leaderboard_backend_config,
                .leaderboard_settlement_directory = std::move(settlement_directory),
                .gateway_queue_packet_limit = read_capacity("GATEWAY_TCP_QUEUE_MAX_PACKETS", 4096),
                .gateway_queue_body_limit =
                    read_capacity("GATEWAY_TCP_QUEUE_MAX_BODY_BYTES", 32 * 1024 * 1024),
                .settlement_limits = {.batches =
                                          read_capacity("GATEWAY_SETTLEMENT_MAX_BATCHES", 4096),
                                      .bytes = read_capacity("GATEWAY_SETTLEMENT_MAX_BYTES",
                                                             64 * 1024 * 1024)},
            },
            std::move(io_engine));
#ifdef BOOST_BUILD_GRPC
        std::unique_ptr<v2::grpc::GrpcGatewayAdapter> grpc_adapter;
        if (enable_grpc) {
            grpc_adapter = std::make_unique<v2::grpc::GrpcGatewayAdapter>(
                grpc_port.value_or(50051),
                v2::grpc::GrpcGatewayAdapter::BackendOptions{
                    .login_backend_config = login_backend_config,
                    .room_backend_config = room_backend_config,
                    .battle_backend_config = battle_backend_config,
                    .matchmaking_backend_config = matchmaking_backend_config,
                    .leaderboard_backend_config = leaderboard_backend_config,
                });
            if (!grpc_adapter->start()) {
                throw std::runtime_error("failed to start gRPC gateway adapter");
            }
        }
#endif
        server.start();
        std::signal(SIGINT, handle_signal);
        std::signal(SIGTERM, handle_signal);
        const auto print_diagnostics_json = has_flag(argc, argv, "--diagnostics-json");
        fmt::print("v2 gateway demo listening on port {} with {} io cores acceptor_core={}\n",
                   server.local_port(), server.io_core_count(),
                   server.acceptor_core_id().value_or(0));
        for (const auto& snapshot : server.io_core_snapshot()) {
            fmt::print(
                "  io_core={} active_sessions={} accepted_sessions={} outbound_dispatches={}\n",
                snapshot.core_id, snapshot.active_sessions, snapshot.accepted_sessions,
                snapshot.outbound_dispatches);
        }
        if (http_port.has_value()) {
            fmt::print("v2 gateway diagnostics HTTP listening on port {}\n", *http_port);
            fmt::print("  GET /health\n");
            fmt::print("  GET /metrics\n");
            fmt::print("  GET /metrics/json\n");
            fmt::print("  GET /metrics/diagnostics\n");
            fmt::print("  GET /metrics/diagnostics/json\n");
        }
        if (print_diagnostics_json) {
            fmt::print("{}\n", server.diagnostics_json());
        }
#ifdef BOOST_BUILD_GRPC
        if (enable_grpc && grpc_adapter) {
            fmt::print("v2 gateway grpc listening on port {}\n", grpc_adapter->port());
        }
#endif
        while (g_keep_running.load(std::memory_order_relaxed)) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }
        server.stop();
#ifdef BOOST_BUILD_GRPC
        if (grpc_adapter) {
            grpc_adapter->stop();
        }
#endif
        return 0;
    } catch (const std::exception& ex) {
        fmt::print(stderr, "v2_gateway_demo failed: {}\n", ex.what());
        return EXIT_FAILURE;
    }
}
