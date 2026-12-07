// 按服务标识匹配已注册的转发回调，协议处理与实际传输由调用方装配。
#pragma once

#include "net/client_protocol_ids.h"
#include "net/message_dispatcher.h"
#include "net/tcp_session.h"

#include <cstdint>
#include <functional>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>

namespace net {

// 多进程路由的内部服务标识符
enum class ServiceId : std::uint16_t {
    kGateway = 1,
    kLogin = 2,
    kRoom = 3,
    kBattle = 4,
};

class ServiceRouter {
  public:
    using ForwardHandler = std::function<void(const DispatchContext&)>;

    void register_service(ServiceId service_id, ForwardHandler handler) {
        std::unique_lock lock(mutex_);
        services_[service_id] = std::move(handler);
    }

    // 送一个消息给注册为目标服务的操作员。
    // 返回 false 如果没有任何处理器注册用于该服务。
    bool route(ServiceId target, const DispatchContext& context) const {
        ForwardHandler handler;
        {
            std::shared_lock lock(mutex_);
            const auto it = services_.find(target);
            if (it == services_.end()) {
                return false;
            }
            handler = it->second;
        }
        handler(context);
        return true;
    }

    [[nodiscard]] std::size_t service_count() const {
        std::shared_lock lock(mutex_);
        return services_.size();
    }

  private:
    mutable std::shared_mutex mutex_;
    std::unordered_map<ServiceId, ForwardHandler> services_;
};

} // namespace net
