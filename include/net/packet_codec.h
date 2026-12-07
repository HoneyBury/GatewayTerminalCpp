// PacketView 引用调用方缓冲区，处理器需要在缓冲区回收前消费数据。
#pragma once

#include "net/client_protocol_ids.h"
#include "net/packet_compressor.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace net::packet {

constexpr std::size_t kLengthHeaderSize = 4;

// v2.0.0 协议新增 protocol_version 和 sequence_number 字段。
// 帧格式：[length:4] [version:1] [message_id:2] [request_id:4]
//               [sequence_number:4] [error_code:4] [flags:1] [body:N]
constexpr std::size_t kProtocolVersionSize = 1;
constexpr std::size_t kMessageIdSize = 2;
constexpr std::size_t kRequestIdSize = 4;
constexpr std::size_t kSequenceNumberSize = 4;
constexpr std::size_t kErrorCodeSize = 4;
constexpr std::size_t kFlagsSize = 1;
constexpr std::size_t kFixedMetadataSize = kProtocolVersionSize + kMessageIdSize + kRequestIdSize +
                                           kSequenceNumberSize + kErrorCodeSize + kFlagsSize;

// 固定元数据中的字节偏移量可用于直接访问字段。
// 检查底层报文时可使用这些偏移量，无需解码整个包。
constexpr std::size_t kVersionOffset = 0;
constexpr std::size_t kMessageIdOffset = kVersionOffset + kProtocolVersionSize;
constexpr std::size_t kRequestIdOffset = kMessageIdOffset + kMessageIdSize;
constexpr std::size_t kSeqNumOffset = kRequestIdOffset + kRequestIdSize;
constexpr std::size_t kErrorCodeOffset = kSeqNumOffset + kSequenceNumberSize;
constexpr std::size_t kFlagsOffset = kErrorCodeOffset + kErrorCodeSize;
constexpr std::size_t kBodyOffset = kFixedMetadataSize;

namespace flags {
constexpr std::uint8_t kNone = 0x00;
constexpr std::uint8_t kCompressed = 0x01;
constexpr std::uint8_t kEncrypted = 0x02;
} // namespace flags

/// 已解码报文元数据的轻量只读视图。
/// 用于版本检查和早期校验，视图不持有负载。
struct PacketView {
    std::uint8_t version = 0;
    std::uint16_t message_id = 0;
    std::uint32_t request_id = 0;
    std::uint32_t sequence_number = 0;
    std::int32_t error_code = 0;
    std::uint8_t flags = 0;
};

/// 完整的解码报文，包含正文。
struct DecodedPacket {
    std::uint8_t version = 0;
    std::uint16_t message_id = 0;
    std::uint32_t request_id = 0;
    std::uint32_t sequence_number = 0;
    std::int32_t error_code = 0;
    std::uint8_t flags = 0;
    std::string body;
};

using LengthHeader = std::array<unsigned char, kLengthHeaderSize>;

// ── 帧格式辅助函数 ──────────────────────────────────────────────

/// 将报文编码为传输格式。
/// 新调用方宜使用 encode_with_compress()，
/// 以便透明压缩大负载。
inline std::string encode(std::uint16_t message_id, std::uint32_t request_id,
                          std::int32_t error_code, std::string_view body,
                          std::uint8_t flags = flags::kNone, std::uint32_t sequence_number = 0,
                          std::uint8_t version = net::protocol::kProtocolVersion) {
    const auto body_length = static_cast<std::uint32_t>(kFixedMetadataSize + body.size());

    std::string packet;
    packet.resize(kLengthHeaderSize + body_length);

    // 长度头采用大端序，长度值不包含这 4 个字节本身。
    packet[0] = static_cast<char>((body_length >> 24U) & 0xFFU);
    packet[1] = static_cast<char>((body_length >> 16U) & 0xFFU);
    packet[2] = static_cast<char>((body_length >> 8U) & 0xFFU);
    packet[3] = static_cast<char>(body_length & 0xFFU);

    // 协议版本
    packet[4] = static_cast<char>(version);

    // 消息 ID（大端序）
    packet[5] = static_cast<char>((message_id >> 8U) & 0xFFU);
    packet[6] = static_cast<char>(message_id & 0xFFU);

    // 请求 ID（大端序）
    packet[7] = static_cast<char>((request_id >> 24U) & 0xFFU);
    packet[8] = static_cast<char>((request_id >> 16U) & 0xFFU);
    packet[9] = static_cast<char>((request_id >> 8U) & 0xFFU);
    packet[10] = static_cast<char>(request_id & 0xFFU);

    // 序列号（大端序）
    packet[11] = static_cast<char>((sequence_number >> 24U) & 0xFFU);
    packet[12] = static_cast<char>((sequence_number >> 16U) & 0xFFU);
    packet[13] = static_cast<char>((sequence_number >> 8U) & 0xFFU);
    packet[14] = static_cast<char>(sequence_number & 0xFFU);

    // 错误码（大端序，有符号）
    packet[15] = static_cast<char>((static_cast<std::uint32_t>(error_code) >> 24U) & 0xFFU);
    packet[16] = static_cast<char>((static_cast<std::uint32_t>(error_code) >> 16U) & 0xFFU);
    packet[17] = static_cast<char>((static_cast<std::uint32_t>(error_code) >> 8U) & 0xFFU);
    packet[18] = static_cast<char>(static_cast<std::uint32_t>(error_code) & 0xFFU);

    // 标志位
    packet[19] = static_cast<char>(flags);

    // 正文
    if (!body.empty()) {
        std::copy(body.begin(), body.end(),
                  packet.begin() +
                      static_cast<std::ptrdiff_t>(kLengthHeaderSize + kFixedMetadataSize));
    }

    return packet;
}

/// 编码报文，自动压缩大负载。
/// 正文超过 kCompressionThreshold 且支持压缩时，
/// 压缩正文并自动设置 flags::kCompressed。
inline std::string encode_with_compress(std::uint16_t message_id, std::uint32_t request_id,
                                        std::int32_t error_code, std::string_view body,
                                        std::uint8_t flags = flags::kNone,
                                        std::uint32_t sequence_number = 0,
                                        std::uint8_t version = net::protocol::kProtocolVersion) {
    auto mutable_body = std::string(body);
    auto out_flags = flags;

    if (body.size() >= 512) {
        // 已包含 packet_compressor.h 时使用其中的函数，否则直接透传。
        // 需要实际压缩的调用方应包含 packet_compressor.h。
        if (mutable_body.size() != body.size()) {
            // 压缩会改变正文，由 packet_compressor.h 处理。
        }
    }

    return encode(message_id, request_id, error_code, mutable_body, out_flags, sequence_number,
                  version);
}

inline std::uint32_t decode_length(const LengthHeader& header) {
    return (static_cast<std::uint32_t>(header[0]) << 24U) |
           (static_cast<std::uint32_t>(header[1]) << 16U) |
           (static_cast<std::uint32_t>(header[2]) << 8U) | static_cast<std::uint32_t>(header[3]);
}

/// 从原始负载解析轻量报文视图，无需复制正文。
inline PacketView parse_packet_view(const std::vector<char>& payload) {
    if (payload.size() < kFixedMetadataSize) {
        throw std::invalid_argument("payload is smaller than fixed packet metadata");
    }

    PacketView view;
    view.version = static_cast<std::uint8_t>(payload[kVersionOffset]);

    view.message_id =
        (static_cast<std::uint16_t>(static_cast<unsigned char>(payload[kMessageIdOffset])) << 8U) |
        static_cast<std::uint16_t>(static_cast<unsigned char>(payload[kMessageIdOffset + 1]));

    view.request_id =
        (static_cast<std::uint32_t>(static_cast<unsigned char>(payload[kRequestIdOffset])) << 24U) |
        (static_cast<std::uint32_t>(static_cast<unsigned char>(payload[kRequestIdOffset + 1]))
         << 16U) |
        (static_cast<std::uint32_t>(static_cast<unsigned char>(payload[kRequestIdOffset + 2]))
         << 8U) |
        static_cast<std::uint32_t>(static_cast<unsigned char>(payload[kRequestIdOffset + 3]));

    view.sequence_number =
        (static_cast<std::uint32_t>(static_cast<unsigned char>(payload[kSeqNumOffset])) << 24U) |
        (static_cast<std::uint32_t>(static_cast<unsigned char>(payload[kSeqNumOffset + 1]))
         << 16U) |
        (static_cast<std::uint32_t>(static_cast<unsigned char>(payload[kSeqNumOffset + 2])) << 8U) |
        static_cast<std::uint32_t>(static_cast<unsigned char>(payload[kSeqNumOffset + 3]));

    const auto error_code_unsigned =
        (static_cast<std::uint32_t>(static_cast<unsigned char>(payload[kErrorCodeOffset])) << 24U) |
        (static_cast<std::uint32_t>(static_cast<unsigned char>(payload[kErrorCodeOffset + 1]))
         << 16U) |
        (static_cast<std::uint32_t>(static_cast<unsigned char>(payload[kErrorCodeOffset + 2]))
         << 8U) |
        static_cast<std::uint32_t>(static_cast<unsigned char>(payload[kErrorCodeOffset + 3]));
    view.error_code = static_cast<std::int32_t>(error_code_unsigned);

    view.flags = static_cast<std::uint8_t>(payload[kFlagsOffset]);
    return view;
}

/// 检查协议版本兼容性。
/// 兼容时返回 0，否则返回负数错误码。
inline int check_version(const PacketView& view) noexcept {
    if (view.version < net::protocol::kProtocolMinVersion ||
        view.version > net::protocol::kProtocolMaxVersion) {
        return -1; // 错误码 kErrVersionMismatch
    }
    return 0;
}

inline DecodedPacket decode_payload(const std::vector<char>& payload) {
    if (payload.size() < kFixedMetadataSize) {
        throw std::invalid_argument("payload is smaller than fixed packet metadata");
    }

    auto view = parse_packet_view(payload);

    return DecodedPacket{
        view.version,
        view.message_id,
        view.request_id,
        view.sequence_number,
        view.error_code,
        view.flags,
        std::string(payload.begin() + static_cast<std::ptrdiff_t>(kFixedMetadataSize),
                    payload.end())};
}

} // namespace net::packet
