# 直接使用网络层的 Echo 客户端可用于检查基础 TCP 收发。
add_executable(echo_client
    tcp_echo_client_main.cpp
)
target_link_libraries(echo_client
    PRIVATE
        project_net
)
apply_project_warnings(echo_client)
