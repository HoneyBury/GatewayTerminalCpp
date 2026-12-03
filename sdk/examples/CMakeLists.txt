# 两种 TCP 客户端示例通过 SDK 连接独立运行的服务端。
add_executable(sdk_echo_client echo_client/sdk_echo_client_main.cpp)
target_link_libraries(sdk_echo_client PRIVATE boost_gateway_sdk)
if(COMMAND apply_project_warnings)
    apply_project_warnings(sdk_echo_client)
endif()

add_executable(sdk_full_flow_client full_flow_client/sdk_full_flow_client_main.cpp)
target_link_libraries(sdk_full_flow_client PRIVATE boost_gateway_sdk nlohmann_json::nlohmann_json)
if(COMMAND apply_project_warnings)
    apply_project_warnings(sdk_full_flow_client)
endif()
