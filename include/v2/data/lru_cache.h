// 通过访问顺序淘汰最近最少使用的条目，容量限制作用于整个缓存。
#pragma once

#include <cstddef>
#include <list>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace v2::data {

template <typename K, typename V> class LruCache {
  public:
    explicit LruCache(std::size_t max_size = 10000) : max_size_(max_size) {}

    [[nodiscard]] std::shared_ptr<const V> get(const K& key) const {
        std::shared_lock lock(mutex_);
        auto it = map_.find(key);
        if (it == map_.end()) {
            return nullptr;
        }
        // 转向前面 (最近使用)
        list_.splice(list_.begin(), list_, it->second);
        return std::make_shared<const V>(it->second->second);
    }

    /// 放一个关键值对，返回被驱逐的入口。
    std::optional<std::pair<K, V>> put(const K& key, const V& value) {
        std::unique_lock lock(mutex_);
        std::optional<std::pair<K, V>> evicted;
        auto it = map_.find(key);
        if (it != map_.end()) {
            // 关键存在：更新值并转向前方
            it->second->second = value;
            list_.splice(list_.begin(), list_, it->second);
            return evicted;
        }
        // 如果有容量，驱逐出境
        if (map_.size() >= max_size_) {
            auto lru = list_.back();
            evicted = std::move(lru);
            map_.erase(evicted->first);
            list_.pop_back();
        }
        // 在前面插入
        list_.emplace_front(key, value);
        map_[key] = list_.begin();
        return evicted;
    }

    void remove(const K& key) {
        std::unique_lock lock(mutex_);
        auto it = map_.find(key);
        if (it != map_.end()) {
            list_.erase(it->second);
            map_.erase(it);
        }
    }

    void clear() {
        std::unique_lock lock(mutex_);
        list_.clear();
        map_.clear();
    }

    [[nodiscard]] std::size_t size() const {
        std::shared_lock lock(mutex_);
        return map_.size();
    }

    [[nodiscard]] std::size_t max_size() const {
        std::shared_lock lock(mutex_);
        return max_size_;
    }

    [[nodiscard]] bool contains(const K& key) const {
        std::shared_lock lock(mutex_);
        auto it = map_.find(key);
        if (it == map_.end()) {
            return false;
        }
        // 在接入时向前移动 (LRU 订单)
        list_.splice(list_.begin(), list_, it->second);
        return true;
    }

    /// 在所有条目中重复 (只可阅读).
    template <typename F> void for_each(F&& func) const {
        std::shared_lock lock(mutex_);
        for (const auto& [key, value] : list_) {
            func(key, value);
        }
    }

    /// 在一个向量中排泄所有输入，然后清除缓存。
    [[nodiscard]] std::vector<std::pair<K, V>> drain() {
        std::unique_lock lock(mutex_);
        std::vector<std::pair<K, V>> result;
        result.reserve(list_.size());
        for (auto& [key, value] : list_) {
            result.emplace_back(std::move(key), std::move(value));
        }
        list_.clear();
        map_.clear();
        return result;
    }

  private:
    using ListType = std::list<std::pair<K, V>>;
    using ListIterator = typename ListType::iterator;

    std::size_t max_size_;
    mutable std::shared_mutex mutex_;
    mutable ListType list_;
    std::unordered_map<K, ListIterator> map_;
};

} // namespace v2::data
