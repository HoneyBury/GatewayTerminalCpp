// 请求的读写和连接关闭由同一连接锁协调，转发层按失败阶段决定是否重连。
#include "v2/service/backend_connection.h"

#include "app/logging.h"
#include "v2/service/backend_frame_codec.h"

#include <random>
#include <thread>

namespace v2::service {

namespace asio = boost::asio;
using tcp = asio::ip::tcp;

BackendConnection::BackendConnection(BackendConnectionOptions options)
    : options_(std::move(options)) {}

BackendConnection::~BackendConnection() {
    close();
}

bool BackendConnection::connect() {
    std::scoped_lock lock(mutex_);
    io_context_.restart();
    socket_ = std::make_unique<tcp::socket>(io_context_);

    tcp::resolver resolver(io_context_);
    boost::system::error_code ec;
    auto endpoints = resolver.resolve(options_.host, std::to_string(options_.port), ec);
    if (ec)
        return false;

    bool completed = false;
    bool timed_out = false;
    asio::steady_timer timer(io_context_);
    timer.expires_after(options_.connect_timeout);
    timer.async_wait([this, &timed_out](const boost::system::error_code& timer_ec) {
        if (!timer_ec && socket_) {
            timed_out = true;
            boost::system::error_code ignored;
            socket_->close(ignored);
        }
    });

    asio::async_connect(*socket_, endpoints,
                        [&completed, &ec, &timer](const boost::system::error_code& connect_ec,
                                                  const tcp::endpoint&) {
                            completed = true;
                            ec = connect_ec;
                            timer.cancel();
                        });

    io_context_.run();
    if (!completed || timed_out || ec) {
        close();
        return false;
    }

    // Batch B: allow disabling TLS via env var for backward compatibility
    if (options_.tls_enabled) {
        const char* disable_tls = std::getenv("BOOST_DISABLE_TLS");
        if (disable_tls != nullptr &&
            (std::string(disable_tls) == "1" || std::string(disable_tls) == "true")) {
            options_.tls_enabled = false;
        }
    }

    // v3.0.0: Perform TLS handshake if TLS config is set.
    if (options_.tls_enabled && options_.tls_config.has_value()) {
        if (!tls_handshake()) {
            close();
            return false;
        }
    }

    return true;
}

bool BackendConnection::tls_handshake() {
    if (!options_.tls_config)
        return true;

    const auto& cfg = *options_.tls_config;
    try {
        auto method = boost::asio::ssl::context::tlsv12_client;
        if (cfg.min_version == v3::cluster::TlsSessionConfig::TlsVersion::k13) {
            method = boost::asio::ssl::context::tlsv13_client;
        }
        ssl_context_ = std::make_unique<boost::asio::ssl::context>(method);

        ssl_context_->set_options(
            boost::asio::ssl::context::default_workarounds | boost::asio::ssl::context::no_sslv2 |
            boost::asio::ssl::context::no_sslv3 | boost::asio::ssl::context::no_tlsv1 |
            boost::asio::ssl::context::no_tlsv1_1);

        if (!cfg.cipher_list.empty()) {
            SSL_CTX_set_cipher_list(ssl_context_->native_handle(), cfg.cipher_list.c_str());
        }

        // Load certificates
        if (!cfg.cert.cert_chain_path.empty()) {
            ssl_context_->use_certificate_chain_file(cfg.cert.cert_chain_path);
        }
        if (!cfg.cert.private_key_path.empty()) {
            ssl_context_->use_private_key_file(cfg.cert.private_key_path,
                                               boost::asio::ssl::context::pem);
        }

        // Set verification mode
        if (cfg.verify_mode == v3::cluster::TlsVerifyMode::kNone) {
            ssl_context_->set_verify_mode(boost::asio::ssl::verify_none);
        } else {
            ssl_context_->set_verify_mode(boost::asio::ssl::verify_peer |
                                          boost::asio::ssl::verify_fail_if_no_peer_cert);
            if (!cfg.cert.ca_cert_path.empty()) {
                ssl_context_->load_verify_file(cfg.cert.ca_cert_path);
            }
        }

        ssl_stream_ =
            std::make_unique<boost::asio::ssl::stream<tcp::socket&>>(*socket_, *ssl_context_);

        ssl_stream_->handshake(boost::asio::ssl::stream_base::client);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

bool BackendConnection::try_acquire_permit() {
    if (options_.max_concurrent_requests == 0)
        return true; // unlimited
    auto current = active_requests_.load(std::memory_order_acquire);
    while (current < options_.max_concurrent_requests) {
        if (active_requests_.compare_exchange_weak(current, current + 1,
                                                   std::memory_order_acq_rel)) {
            return true;
        }
    }
    return false;
}

void BackendConnection::release_permit() {
    if (options_.max_concurrent_requests > 0) {
        active_requests_.fetch_sub(1, std::memory_order_release);
    }
}

std::optional<BackendEnvelope> BackendConnection::do_send(BackendEnvelope request,
                                                          std::stop_token stop) {
    // 读写循环在连接所属线程检查取消，避免关停线程跨线程关闭套接字。
    const auto cancelled = [&stop] { return stop.stop_requested(); };
    if (request.correlation_id == 0) {
        request.correlation_id = generate_correlation_id();
    }
    request.source_service = ServiceId::kGateway;

    const auto original_correlation_id = request.correlation_id;
    const auto original_message_type = request.message_type;
    const auto original_target = request.target_service;

    if (ssl_stream_) {
        if (!write_frame(*ssl_stream_, request, options_.timeout, cancelled)) {
            last_failure_stage_ = FailureStage::kWrite;
            LOG_WARN("BackendConnection write failed target={} msg={} corr_id={} tls=1",
                     to_string(original_target), original_message_type, original_correlation_id);
            close_transport(!cancelled());
            return std::nullopt;
        }
        auto response = read_frame(*ssl_stream_, options_.timeout, cancelled);
        if (!response) {
            last_failure_stage_ = FailureStage::kRead;
            LOG_WARN(
                "BackendConnection read timed out target={} msg={} corr_id={} tls=1 timeout_ms={}",
                to_string(original_target), original_message_type, original_correlation_id,
                options_.timeout.count());
            close_transport(!cancelled());
            return std::nullopt;
        }
        return *response;
    }

    if (!write_frame(*socket_, request, options_.timeout, cancelled)) {
        last_failure_stage_ = FailureStage::kWrite;
        LOG_WARN("BackendConnection write failed target={} msg={} corr_id={} tls=0",
                 to_string(original_target), original_message_type, original_correlation_id);
        close_transport(!cancelled());
        return std::nullopt;
    }

    auto response = read_frame(*socket_, options_.timeout, cancelled);
    if (!response) {
        last_failure_stage_ = FailureStage::kRead;
        LOG_WARN("BackendConnection read timed out target={} msg={} corr_id={} tls=0 timeout_ms={}",
                 to_string(original_target), original_message_type, original_correlation_id,
                 options_.timeout.count());
        close_transport(!cancelled());
        return std::nullopt;
    }

    return *response;
}

std::optional<BackendEnvelope>
BackendConnection::attempt_send_with_retry(BackendEnvelope request, std::uint32_t remaining_retries,
                                           std::chrono::milliseconds backoff) {

    // Try once immediately
    auto result = do_send(std::move(request));
    if (result.has_value()) {
        return result;
    }

    // Transient failure and retries remaining
    if (remaining_retries == 0 || backoff.count() == 0) {
        return std::nullopt;
    }

    // Exponential backoff with jitter
    std::random_device rd;
    std::mt19937 gen(rd());
    double jitter_range =
        static_cast<double>(backoff.count()) * options_.retry_options.jitter_factor;
    std::uniform_real_distribution<double> jitter_dist(-jitter_range, jitter_range);
    auto sleep_ms = static_cast<std::int64_t>(backoff.count() + jitter_dist(gen));
    if (sleep_ms < 1)
        sleep_ms = 1;

    LOG_WARN("BackendConnection: retrying in {}ms ({} retries left, failure={})", sleep_ms,
             remaining_retries, static_cast<int>(last_failure_stage_));
    std::this_thread::sleep_for(std::chrono::milliseconds(sleep_ms));

    // Reconnect before retry if connection was closed
    if (!is_connected() || last_failure_stage_ != FailureStage::kNone) {
        if (!connect()) {
            LOG_WARN("BackendConnection: reconnect failed before retry");
        }
    }

    auto next_backoff = std::min(backoff * 2, options_.retry_options.max_backoff);
    return attempt_send_with_retry(std::move(request), remaining_retries - 1, next_backoff);
}

std::optional<BackendEnvelope> BackendConnection::send_request(BackendEnvelope request,
                                                               std::stop_token stop) {
    std::unique_lock lock(mutex_, std::defer_lock);
    if (stop.stop_possible()) {
        // 可取消的后台补交在等待共用连接时也检查关停状态。
        while (!stop.stop_requested() && !lock.try_lock())
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if (stop.stop_requested())
            return std::nullopt;
    } else {
        lock.lock();
    }
    last_failure_stage_ = FailureStage::kNone;

    if (!try_acquire_permit()) {
        last_failure_stage_ = FailureStage::kNotConnected;
        LOG_WARN("BackendConnection: max concurrent requests reached ({})",
                 options_.max_concurrent_requests);
        return std::nullopt;
    }

    if (!socket_ || !socket_->is_open()) {
        last_failure_stage_ = FailureStage::kNotConnected;
        release_permit();
        return std::nullopt;
    }

    auto result = do_send(std::move(request), stop);
    release_permit();
    return result;
}

std::optional<BackendEnvelope> BackendConnection::send_request_with_retry(BackendEnvelope request) {
    std::scoped_lock lock(mutex_);

    if (!try_acquire_permit()) {
        last_failure_stage_ = FailureStage::kNotConnected;
        LOG_WARN("BackendConnection: max concurrent requests reached on retry ({})",
                 options_.max_concurrent_requests);
        return std::nullopt;
    }

    last_failure_stage_ = FailureStage::kNone;

    if (options_.retry_options.max_retries == 0) {
        auto result = do_send(std::move(request));
        release_permit();
        return result;
    }

    auto result = attempt_send_with_retry(std::move(request), options_.retry_options.max_retries,
                                          options_.retry_options.initial_backoff);
    release_permit();
    return result;
}

void BackendConnection::close() {
    close_transport(true);
}

void BackendConnection::close_transport(bool graceful) {
    std::scoped_lock lock(mutex_);
    if (ssl_stream_) {
        // 取消请求时直接释放底层连接，避免等待无响应的 TLS 对端结束会话。
        if (graceful) {
            boost::system::error_code ec;
            ssl_stream_->shutdown(ec);
        }
        ssl_stream_.reset();
    }
    if (socket_) {
        boost::system::error_code ec;
        socket_->close(ec);
    }
    ssl_context_.reset();
    io_context_.stop();
}

bool BackendConnection::is_connected() const {
    std::scoped_lock lock(mutex_);
    if (ssl_stream_) {
        // Check the underlying TCP socket since SSL stream doesn't
        // expose is_open() directly.
        return ssl_stream_->next_layer().is_open();
    }
    return socket_ && socket_->is_open();
}

BackendConnection::Availability BackendConnection::availability() const {
    std::unique_lock<std::recursive_mutex> lock(mutex_, std::try_to_lock);
    if (!lock.owns_lock()) {
        return Availability::kBusy;
    }
    if (ssl_stream_) {
        return ssl_stream_->next_layer().is_open() ? Availability::kConnected
                                                   : Availability::kDisconnected;
    }
    return socket_ && socket_->is_open() ? Availability::kConnected : Availability::kDisconnected;
}

} // namespace v2::service
