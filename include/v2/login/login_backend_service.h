// 登录服务在这一层配置验证器、账号及会话策略，资源统计用于观察进程保留的状态。
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "v2/auth/jwks_key_resolver.h"
#include "v3/cluster/tls_config.h"

namespace v2::login {

struct LoginBackendResourceStats {
    std::size_t account_count = 0;
    std::size_t active_session_count = 0;
    std::size_t retained_token_count = 0;
};

struct LoginBackendOptions {
    std::uint16_t port = 9202;
    // 生产模式是一个外部身份界限：
    // 它只接受RS256 JWTs通过配置的公钥验证，并且不会发行凭证。
    bool production_auth_required = false;
    // JWT配置：
    // - 开发模式接受HMAC秘密或RS256公钥
    // - 生产模式需要 jwt_public_key_pem 并拒绝对称键
    // - 如果没有设置，只有当 production_auth_required
    //   是 false 时返回 dev-mode "token:user_id" 格式
    std::string jwt_secret{};
    std::string jwt_public_key_pem{};
    std::string jwt_private_key_pem{};
    std::unordered_map<std::string, std::string> jwt_key_ring{};
    std::optional<v2::auth::JwksHttpOptions> jwks_http{};
    std::chrono::seconds jwks_ttl{300};
    std::chrono::seconds jwks_stale_grace{900};
    std::chrono::seconds jwks_minimum_refresh_interval{30};
    std::size_t jwks_max_keys = 32;
    std::string jwt_issuer = "boost-gateway";
    std::string jwt_audience{};
    std::optional<v3::cluster::TlsSessionConfig> tls_config{};
};

class LoginBackendService {
  public:
    explicit LoginBackendService(std::uint16_t port);
    explicit LoginBackendService(LoginBackendOptions options);
    ~LoginBackendService();

    void start();
    void stop();
    [[nodiscard]] std::uint16_t local_port() const;
    [[nodiscard]] v2::auth::JwtKeyResolverMetrics identity_key_metrics() const;
    [[nodiscard]] LoginBackendResourceStats resource_stats() const;

  private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace v2::login
