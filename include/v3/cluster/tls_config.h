// 服务间 TLS 策略集中表达证书、信任链与对端验证要求。
#pragma once
// 3.0.0 版本 D7 : TLS /mTLS 配置用于服务间通信。
// 要求 OpenSSL.通过"v3_tls_enabled"标志。

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

namespace v3::cluster {

// ── TLS证书配置 ─────────────────────────────────────────────

struct TlsCertificateConfig {
    std::string cert_chain_path;  // PEM 证书链
    std::string private_key_path; // PEM 私钥
    std::string ca_cert_path;     // 用于 mTLS 校验的 CA 证书
    std::optional<std::string> private_key_password = std::nullopt; // 如果加密
};

// ── TLS同行验证 ───────────────────────────────────────────────

enum class TlsVerifyMode : std::uint8_t {
    kNone = 0,   // 没有验证 (仅为客户)
    kServer = 1, // 验证服务器证书
    kMutual = 2, // 验证双方 (mTLS)
};

// ── TLS会议配置 ─────────────────────────────────────────────────

struct TlsSessionConfig {
    TlsCertificateConfig cert;
    TlsVerifyMode verify_mode = TlsVerifyMode::kMutual;
    bool enable_session_resumption = true;
    std::chrono::seconds session_timeout{300}; // TLS 会议缓存时间

    // 密码偏好
    std::string cipher_list = "ECDHE-ECDSA-AES256-GCM-SHA384:"
                              "ECDHE-RSA-AES256-GCM-SHA384:"
                              "ECDHE-ECDSA-AES128-GCM-SHA256:"
                              "ECDHE-RSA-AES128-GCM-SHA256";

    // 最低 TLS版本
    enum class TlsVersion : std::uint8_t { k12 = 0, k13 = 1 };
    TlsVersion min_version = TlsVersion::k12;
};

// ── 连接安全政策 ─────────────────────────────────────────

struct SecurityPolicy {
    // 要求TLS用于服务间通信 (v3.0.0 默认：true)
    bool require_tls = true;

    // 证书自动旋转间隔 (0 =被禁用)
    std::chrono::hours cert_rotation_interval{720}; // 30 天

    // 证书文件的路径 (通过 ConfigWatcher支持热重载)
    TlsSessionConfig tls_config;

    // 按服务 TLS执行 (允许逐步部署)
    struct ServiceTlsPolicy {
        bool tls_required = true;
        bool mtls_required = false; // 敏感服务的 mTLS
    };
    ServiceTlsPolicy login_policy{.mtls_required = false};
    ServiceTlsPolicy room_policy; // 默认：需要 TLS
    ServiceTlsPolicy battle_policy;
    ServiceTlsPolicy match_policy;
    ServiceTlsPolicy leaderboard_policy{.mtls_required = true}; // 排行榜有PII

    [[nodiscard]] const ServiceTlsPolicy* policy_for(const std::string& service_name) const {
        if (service_name == "login")
            return &login_policy;
        if (service_name == "room")
            return &room_policy;
        if (service_name == "battle")
            return &battle_policy;
        if (service_name == "match")
            return &match_policy;
        if (service_name == "leaderboard")
            return &leaderboard_policy;
        return nullptr;
    }
};

// ── TLS配置构建器 (用于 env/集成) ───────────────────

inline TlsSessionConfig default_tls_config() {
    return TlsSessionConfig{
        .cert =
            {
                .cert_chain_path = "certs/server.crt",
                .private_key_path = "certs/server.key",
                .ca_cert_path = "certs/ca.crt",
            },
        .verify_mode = TlsVerifyMode::kMutual,
    };
}

} // namespace v3::cluster
