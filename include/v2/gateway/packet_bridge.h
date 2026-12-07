// 桥接层用会话句柄操作数据包，调用方可使用不同网络实现。
#pragma once

#include "net/tcp_session.h"
#include "v2/gateway/session_handle.h"

#include <memory>

namespace v2::gateway {

/// 通过SessionHandle为基础的
/// API在网关中处理数据包的抽象界面。
class PacketBridge {
  public:
    virtual ~PacketBridge() = default;

    virtual void on_packet(SessionHandle session, const net::Session::PacketMessage& message) = 0;
    virtual void on_close(SessionHandle session) = 0;
};

} // namespace v2::gateway
