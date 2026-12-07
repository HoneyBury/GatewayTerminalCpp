// 核对 SDK 与服务端的包格式，正文长度和特殊字符应能往返。
// V2:SDK协议编码验证
// 在 SDK 语言中验证协议编码/解码一致性。

#include "net/client_protocol_ids.h"
#include "net/packet_codec.h"
#include <cstring>
#include <gtest/gtest.h>

// ─── C++编码 →解码回路 ────────────────────────────────────

TEST(SdkProtocolTest, CppEncodeDecodeRoundTrip) {
    std::string body = "alice|token:alice_token|Alice";
    auto encoded = net::packet::encode(net::protocol::kLoginRequest, 42, 0, body);

    net::packet::LengthHeader header{};
    std::memcpy(header.data(), encoded.data(), 4);
    const auto total = net::packet::decode_length(header);
    EXPECT_EQ(total, encoded.size() - header.size());

    std::vector<char> payload(encoded.begin() + 4, encoded.end());
    auto decoded = net::packet::decode_payload(payload);

    EXPECT_EQ(decoded.message_id, net::protocol::kLoginRequest);
    EXPECT_EQ(decoded.request_id, 42U);
    EXPECT_EQ(decoded.error_code, 0);
    EXPECT_EQ(decoded.body, body);
}

TEST(SdkProtocolTest, EmptyBodyRoundTrip) {
    auto encoded = net::packet::encode(net::protocol::kHeartbeatRequest, 1, 0, "");

    net::packet::LengthHeader header{};
    std::memcpy(header.data(), encoded.data(), 4);
    const auto total = net::packet::decode_length(header);
    EXPECT_EQ(total, encoded.size() - header.size());

    std::vector<char> payload(encoded.begin() + 4, encoded.end());
    auto decoded = net::packet::decode_payload(payload);

    EXPECT_EQ(decoded.message_id, net::protocol::kHeartbeatRequest);
    EXPECT_TRUE(decoded.body.empty());
}

TEST(SdkProtocolTest, LargeBodyRoundTrip) {
    std::string large(5000, 'x');
    auto encoded = net::packet::encode(net::protocol::kEchoRequest, 100, 0, large);

    net::packet::LengthHeader header{};
    std::memcpy(header.data(), encoded.data(), 4);
    auto total = net::packet::decode_length(header);

    EXPECT_EQ(total, 16U + 5000U);

    std::vector<char> payload(encoded.begin() + 4, encoded.end());
    auto decoded = net::packet::decode_payload(payload);
    EXPECT_EQ(decoded.body.size(), 5000U);
}

TEST(SdkProtocolTest, SpecialCharactersInBody) {
    std::string body = "user:alice\ntoken:abc|def:ghi";
    auto encoded = net::packet::encode(net::protocol::kLoginRequest, 1, 0, body);

    net::packet::LengthHeader header{};
    std::memcpy(header.data(), encoded.data(), 4);

    std::vector<char> payload(encoded.begin() + 4, encoded.end());
    auto decoded = net::packet::decode_payload(payload);
    EXPECT_EQ(decoded.body, body);
}

TEST(SdkProtocolTest, ErrorResponseEncoding) {
    std::string body = "invalid_token";
    auto encoded = net::packet::encode(
        net::protocol::kErrorResponse, 55,
        static_cast<std::int32_t>(net::protocol::ErrorCode::kInvalidToken), body);

    net::packet::LengthHeader header{};
    std::memcpy(header.data(), encoded.data(), 4);

    std::vector<char> payload(encoded.begin() + 4, encoded.end());
    auto decoded = net::packet::decode_payload(payload);

    EXPECT_EQ(decoded.message_id, net::protocol::kErrorResponse);
    EXPECT_EQ(decoded.request_id, 55U);
    EXPECT_EQ(decoded.error_code,
              static_cast<std::int32_t>(net::protocol::ErrorCode::kInvalidToken));
    EXPECT_EQ(decoded.body, body);
}

TEST(SdkProtocolTest, AllMessageIdsEncodeCorrectly) {
    // 检查所有协议消息 IDs编码/解码正确
    std::vector<std::uint16_t> ids = {
        1,    2,                                              // 心跳
        1001, 1002,                                           // 语音
        2001, 2002,                                           // 登录
        3001, 3002, 3003, 3004, 3005, 3006, 3007, 3008, 3009, // 房间
        4001, 4002, 4003, 4004, 4005, 4006,                   // 战斗
        5001, 5005,                                           // 管理员
        9001,                                                 // 错误
    };

    for (auto id : ids) {
        auto encoded = net::packet::encode(id, 1, 0, "test");
        net::packet::LengthHeader header{};
        std::memcpy(header.data(), encoded.data(), 4);
        std::vector<char> payload(encoded.begin() + 4, encoded.end());
        auto decoded = net::packet::decode_payload(payload);
        EXPECT_EQ(decoded.message_id, id) << "msg_id=" << id;
    }
}
