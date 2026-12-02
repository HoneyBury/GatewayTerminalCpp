// TLS 配置集中记录证书、私钥及协议参数，供监听入口创建上下文。
#pragma once

#include <string>

namespace net {

struct TlsConfig {
    bool enabled = false;
    std::string cert_chain_path;
    std::string private_key_path;
    std::string dh_params_path;
};

} // namespace net
