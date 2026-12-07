// 处理器和消息号由注册表关联，消息分派依赖这里保存的回调。
#pragma once

#include "net/message_dispatcher.h"

#include <cstdint>
#include <functional>
#include <vector>

namespace net {

// 服务提供方便的辅助员，用于批量申报和注册处理人员。
class HandlerRegistry {
  public:
    using Handler = MessageDispatcher::Handler;

    HandlerRegistry& add(std::uint16_t message_id, Handler handler) {
        entries_.push_back({message_id, std::move(handler)});
        return *this;
    }

    void register_all(MessageDispatcher& dispatcher) const {
        for (const auto& entry : entries_) {
            dispatcher.register_handler(entry.message_id, entry.handler);
        }
    }

  private:
    struct Entry {
        std::uint16_t message_id;
        Handler handler;
    };
    std::vector<Entry> entries_;
};

} // namespace net
