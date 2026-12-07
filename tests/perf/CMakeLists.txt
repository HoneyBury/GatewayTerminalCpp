# TCP 基准可独立构建，启用 gRPC 时才加入对应协议对照。
# — gRPC与 TCP协议基准。
#
# 要求BOOST_BUILD_GRPC = ON为 gRPC基准路径。
# TCP基准使用现有v2::service::BackendConnection
# ,不管gRPC是否可用。

add_executable(grpc_vs_tcp_perf_test
    grpc_vs_tcp_perf_test.cpp
)

target_link_libraries(grpc_vs_tcp_perf_test
    PRIVATE
        project_v2
)

if(BOOST_BUILD_GRPC)
    target_include_directories(grpc_vs_tcp_perf_test
        PRIVATE
            ${CMAKE_SOURCE_DIR}/src
    )
    target_compile_definitions(grpc_vs_tcp_perf_test
        PRIVATE
            BOOST_BUILD_GRPC
    )
    target_link_libraries(grpc_vs_tcp_perf_test
        PRIVATE
            project_proto
    )
endif()

apply_project_warnings(grpc_vs_tcp_perf_test)
