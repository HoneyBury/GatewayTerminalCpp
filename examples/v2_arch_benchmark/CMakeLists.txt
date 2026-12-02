# 架构基准链接服务库，直接调用框架组件测量本地开销。
add_executable(v2_arch_benchmark
    gateway_architecture_benchmark_main.cpp
)
target_link_libraries(v2_arch_benchmark
    PRIVATE
        project_v2
)
apply_project_warnings(v2_arch_benchmark)
