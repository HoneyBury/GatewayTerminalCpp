// 检查文件时间戳的定时器由调用方提供的 executor 驱动，变更回调在该执行环境内触发。
#pragma once

#include "app/application_config.h"
#include "app/logging.h"

#include <boost/asio/steady_timer.hpp>

#include <chrono>
#include <filesystem>
#include <functional>
#include <string>

namespace app::config {

class ConfigWatcher {
  public:
    using ReloadCallback = std::function<void(const GatewayAppConfig& new_config)>;

    ConfigWatcher(boost::asio::any_io_executor ex, std::filesystem::path path,
                  ReloadCallback on_reload)
        : timer_(ex), path_(std::move(path)), on_reload_(std::move(on_reload)) {}

    void start(std::chrono::seconds interval = std::chrono::seconds(5)) {
        interval_ = interval;
        last_write_ = std::filesystem::last_write_time(path_);
        arm_timer();
    }

    void stop() {
        timer_.cancel();
    }

  private:
    void arm_timer() {
        timer_.expires_after(interval_);
        timer_.async_wait([this](boost::system::error_code ec) {
            if (ec)
                return;
            check_and_reload();
            arm_timer();
        });
    }

    void check_and_reload() {
        boost::system::error_code ec;
        const auto current = std::filesystem::last_write_time(path_, ec);
        if (ec)
            return;

        if (current > last_write_) {
            last_write_ = current;
            if (auto new_config = try_load_gateway_config(path_)) {
                if (on_reload_)
                    on_reload_(*new_config);
            } else {
                LOG_WARN("ConfigWatcher: reload skipped for {} (missing or invalid config)",
                         path_.string());
            }
        }
    }

    boost::asio::steady_timer timer_;
    std::filesystem::path path_;
    std::filesystem::file_time_type last_write_;
    std::chrono::seconds interval_{5};
    ReloadCallback on_reload_;
};

} // namespace app::config
