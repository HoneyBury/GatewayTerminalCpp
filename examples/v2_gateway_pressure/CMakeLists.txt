# 压力客户端作为独立程序运行，可和被测网关分别统计资源占用。
add_executable(v2_gateway_pressure
    gateway_pressure_main.cpp
)
target_link_libraries(v2_gateway_pressure
    PRIVATE
        project_v2
)
apply_project_warnings(v2_gateway_pressure)
