// 读写有界帧时支持检查取消状态，套接字由当前执行操作的线程访问。
#pragma once

#include "v2/service/backend_envelope.h"

#include <boost/asio.hpp>
#include <boost/asio/ssl.hpp>

#include <chrono>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace v2::service {

inline constexpr std::size_t kFrameLengthHeaderSize = 4;
using FrameOperationCancelled = std::function<bool()>;

[[nodiscard]] std::string encode_frame(const BackendEnvelope& envelope);

[[nodiscard]] std::optional<BackendEnvelope> decode_frame(std::string_view json_bytes);

[[nodiscard]] std::optional<BackendEnvelope>
read_frame(boost::asio::ip::tcp::socket& socket,
           std::chrono::milliseconds timeout = std::chrono::milliseconds(5000),
           FrameOperationCancelled cancelled = {});

// 简单和TLS操作使用有限的非封锁循环，
// 以便拥有会议线可以观察服务器取消而不关闭跨线程。
[[nodiscard]] std::optional<BackendEnvelope>
read_frame(boost::asio::ssl::stream<boost::asio::ip::tcp::socket&>& stream,
           std::chrono::milliseconds timeout = std::chrono::milliseconds(5000),
           FrameOperationCancelled cancelled = {});

bool write_frame(boost::asio::ip::tcp::socket& socket, const BackendEnvelope& envelope,
                 std::chrono::milliseconds timeout = std::chrono::milliseconds(5000),
                 FrameOperationCancelled cancelled = {});

// 3.0.0:通过 SSL 流写一个框架。
bool write_frame(boost::asio::ssl::stream<boost::asio::ip::tcp::socket&>& stream,
                 const BackendEnvelope& envelope,
                 std::chrono::milliseconds timeout = std::chrono::milliseconds(5000),
                 FrameOperationCancelled cancelled = {});

} // namespace v2::service
