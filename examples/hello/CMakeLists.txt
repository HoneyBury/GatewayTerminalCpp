# 通过最小可执行目标验证基础库能够被外部入口链接。
add_executable(example_hello_world
    hello_world_main.cpp
)
target_link_libraries(example_hello_world
    PRIVATE
        project_app
        project_hello
)
apply_project_warnings(example_hello_world)
