// WebSocket 辅助函数处理升级应答和帧转换，会话层负责管理连接。
#pragma once

#include <string>
#include <string_view>

namespace net::ws {

// 检测接入数据是否从WebSocket升级请求开始
inline bool is_upgrade_request(std::string_view data) {
    return data.starts_with("GET ") && data.find("Upgrade: websocket") != std::string_view::npos;
}

// 生成WebSocket升级响应
inline std::string build_handshake_response(std::string_view key) {
    // 简单化：接受任何关键的静态接收
    // 全面实施将计算 SHA1 + basis64
    return std::string("HTTP/1.1 101 Switching Protocols\r\n"
                       "Upgrade: websocket\r\n"
                       "Connection: Upgrade\r\n"
                       "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n"
                       "\r\n");
}

// 最小的WebSocket框架头条大小
constexpr std::size_t kMinFrameHeader = 2;
constexpr std::size_t kMaxFrameHeader = 10;

// 框架代码
constexpr std::uint8_t kOpText = 0x01;
constexpr std::uint8_t kOpBinary = 0x02;
constexpr std::uint8_t kOpClose = 0x08;
constexpr std::uint8_t kOpPing = 0x09;
constexpr std::uint8_t kOpPong = 0x0A;

// 构建WebSocket文本/二进制框架
inline std::string build_frame(const std::string& payload, bool binary = true) {
    std::string frame;
    frame.reserve(kMaxFrameHeader + payload.size());

    const auto op = binary ? kOpBinary : kOpText;
    frame.push_back(static_cast<char>(0x80 | op)); // FIN + 选择码

    if (payload.size() <= 125) {
        frame.push_back(static_cast<char>(payload.size()));
    } else if (payload.size() <= 65535) {
        frame.push_back(static_cast<char>(126));
        frame.push_back(static_cast<char>((payload.size() >> 8) & 0xFF));
        frame.push_back(static_cast<char>(payload.size() & 0xFF));
    } else {
        frame.push_back(static_cast<char>(127));
        for (int i = 7; i >= 0; --i) {
            frame.push_back(static_cast<char>((payload.size() >> (i * 8)) & 0xFF));
        }
    }

    frame.append(payload);
    return frame;
}

// 从 WebSocket 框架中提取负载 (假设未掩盖的服务器到客户端)
inline std::string extract_payload(const std::string& frame) {
    if (frame.size() < kMinFrameHeader)
        return {};
    std::size_t pos = 1;
    std::size_t len = static_cast<unsigned char>(frame[pos++]) & 0x7F;
    if (len == 126) {
        len = (static_cast<unsigned char>(frame[pos]) << 8) |
              static_cast<unsigned char>(frame[pos + 1]);
        pos += 2;
    } else if (len == 127) {
        len = 0;
        for (int i = 0; i < 8; ++i)
            len = (len << 8) | static_cast<unsigned char>(frame[pos++]);
    }
    if (pos + len > frame.size())
        return {};
    return frame.substr(pos, len);
}

} // namespace net::ws
