// Actor 生命周期和消息回调由运行时驱动，可选快照接口供具备恢复能力的 Actor 实现。
#pragma once

#include <chrono>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "v2/actor/actor_ref.h"

namespace v2::actor {} // namespace v2::actor

namespace v2::runtime {

class ActorSystem;
class ScheduleHandle;

} // namespace v2::runtime

namespace v2::actor {

class Snapshotable {
  public:
    virtual ~Snapshotable() = default;

    // 返回表示当前状态的 string JSON.
    // 如果没有支持快照或失败，返回空串。
    [[nodiscard]] virtual std::string take_snapshot() const = 0;

    // 从 JSON快照字符串恢复状态。
    // 成功时返回 true。
    virtual bool restore_from_snapshot(const std::string& snapshot_data) = 0;
};

class Actor : public Snapshotable {
  public:
    virtual ~Actor() = default;

    virtual void on_start() {}
    virtual void on_stop() {}
    virtual void on_message(Message&& message) = 0;

    ActorId id() const noexcept {
        return self_.actor_id();
    }
    ActorRef self() const noexcept {
        return self_;
    }
    ActorRef parent() const noexcept {
        return parent_;
    }

    // 默认快照实现 (对于不需要的Actor无需)
    [[nodiscard]] std::string take_snapshot() const override {
        return {};
    }
    bool restore_from_snapshot(const std::string&) override {
        return false;
    }

  protected:
    void tell(const ActorRef& target, Message message) const;
    void tell_after(const ActorRef& target, Message message, std::size_t dispatch_delay) const;
    void tell_after(const ActorRef& target, Message message,
                    std::chrono::steady_clock::duration delay) const;
    [[nodiscard]] ScheduleId schedule_after(const ActorRef& target, Message message,
                                            std::chrono::steady_clock::duration delay);
    [[nodiscard]] ScheduleId schedule_after(const ActorRef& target, Message message,
                                            std::chrono::steady_clock::time_point ready_at);
    [[nodiscard]] ScheduleId schedule_every(const ActorRef& target, Message message,
                                            std::chrono::steady_clock::duration initial_delay,
                                            std::chrono::steady_clock::duration interval);
    [[nodiscard]] ScheduleId schedule_every(const ActorRef& target, Message message,
                                            std::chrono::steady_clock::duration initial_delay,
                                            std::chrono::steady_clock::duration interval,
                                            std::size_t max_repetitions);
    [[nodiscard]] v2::runtime::ScheduleHandle
    schedule_owned(const ActorRef& target, Message message,
                   std::chrono::steady_clock::duration interval);
    [[nodiscard]] v2::runtime::ScheduleHandle
    schedule_owned(const ActorRef& target, Message message,
                   std::chrono::steady_clock::duration initial_delay,
                   std::chrono::steady_clock::duration interval);
    bool cancel_schedule(ScheduleId schedule_id);

  private:
    friend class v2::runtime::ActorSystem;

    void bind(ActorRef self_ref, ActorRef parent_ref) noexcept {
        self_ = self_ref;
        parent_ = parent_ref;
    }
    void track_schedule(ScheduleId schedule_id);
    void cancel_all_owned_schedules();

    ActorRef self_;
    ActorRef parent_;
    std::vector<ScheduleId> owned_schedules_;
};

} // namespace v2::actor
