# 邮箱基准运行多个生产者线程，显式链接系统线程库。
find_package(Threads REQUIRED)

add_executable(v2_mailbox_benchmark
    actor_mailbox_benchmark_main.cpp
)
target_include_directories(v2_mailbox_benchmark
    PRIVATE
        "${PROJECT_SOURCE_DIR}/include"
)
target_link_libraries(v2_mailbox_benchmark
    PRIVATE
        Threads::Threads
)
apply_project_warnings(v2_mailbox_benchmark)
