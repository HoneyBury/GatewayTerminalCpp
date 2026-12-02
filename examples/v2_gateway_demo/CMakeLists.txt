# Gateway 演示入口组装网络和运行时。启用 gRPC 时另行链接生成协议目标。
add_executable(v2_gateway_demo
    gateway_server_main.cpp
)
target_link_libraries(v2_gateway_demo
    PRIVATE
        project_v2
)
apply_project_warnings(v2_gateway_demo)
