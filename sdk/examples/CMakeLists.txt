# 两种 TCP 客户端示例只链接 SDK，服务端作为独立进程运行。
add_executable(sdk_echo_client echo_client/main.cpp)
target_link_libraries(sdk_echo_client PRIVATE boost_gateway_sdk)
if(COMMAND apply_project_warnings)
    apply_project_warnings(sdk_echo_client)
endif()

add_executable(sdk_full_flow_client full_flow_client/main.cpp)
target_link_libraries(sdk_full_flow_client PRIVATE boost_gateway_sdk)
if(COMMAND apply_project_warnings)
    apply_project_warnings(sdk_full_flow_client)
endif()
