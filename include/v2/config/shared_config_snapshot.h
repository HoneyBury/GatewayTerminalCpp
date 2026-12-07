// 读者持有不可变配置快照。更新时替换共享指针，在途读者可以继续使用旧快照。
#pragma once

#include <atomic>
#include <memory>

namespace v2::config {

/// 围绕一个不可变的配置快照。
/// 使用std::shared_ptr <const
/// T>用于无锁阅读和阅读复制更新语义。
template <typename T> class SharedConfig {
  public:
    SharedConfig() : ptr_(std::make_shared<const T>()) {}
    explicit SharedConfig(T config) : ptr_(std::make_shared<const T>(std::move(config))) {}

    /// 通过原子读取当前配置快照。
    /// 调用方持有shared_ptr <const T> 即使另一个线
    /// 程同时调用更新 (() 也仍然有效。
    [[nodiscard]] std::shared_ptr<const T> read() const {
        return std::atomic_load(&ptr_);
    }

    /// 通过一个新的快照来替换配置。
    void update(T config) {
        std::atomic_store(&ptr_, std::make_shared<const T>(std::move(config)));
    }

    /// 通过突变函数更新 (建议锁定模式).
    /// 突变器接收了一份可以修改的副本;结果是原子存储的。
    template <typename Fn> void mutate(Fn&& fn) {
        auto old = read();
        auto updated = std::make_shared<T>(*old);
        fn(*updated);
        std::atomic_store(&ptr_, std::move(updated));
    }

  private:
    std::shared_ptr<const T> ptr_;
};

} // namespace v2::config
