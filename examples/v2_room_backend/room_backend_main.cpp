// 房间后端入口装配监听参数和房间生命周期配置，网关经服务信封访问。
#include "app/application_config.h"
#include "app/graceful_shutdown.h"
#include "app/logging.h"
#include "v2/platform/highres_timer.h"
#include "v2/room/room_backend_service.h"

#include <boost/asio/io_context.hpp>

#include <iostream>
#include <string>

int main(int argc, char* argv[]) {
    [[maybe_unused]] const v2::platform::HighResTimer hi_res_timer;
    app::logging::init("v2_room_backend");

    const auto config_path = app::config::resolve_backend_config_path(
        "room", argc, argv, "config/environments/local/room.json");
    auto config = app::config::load_backend_service_config("room", config_path, 9302);
    if (argc > 1 && std::string(argv[1]) != "--config") {
        config.port = static_cast<std::uint16_t>(std::stoi(argv[1]));
    }

    boost::asio::io_context shutdown_context;
    app::GracefulShutdown shutdown(shutdown_context.get_executor(), {});
    shutdown.start();

    v2::room::RoomBackendService service(config.port, config.battle_max_frames.value_or(3));
    service.set_tls_config(config.tls_config);
    service.start();
    std::cout << "v2_room_backend: listening on port " << service.local_port() << std::endl;
    std::cout << "v2_room_backend: running (Ctrl+C to stop)" << std::endl;

    shutdown_context.run();

    service.stop();
    std::cout << "v2_room_backend: stopped" << std::endl;
    return 0;
}
