# 将房间服务构建为独立进程，端到端测试与部署均可启动该目标。
add_executable(v2_room_backend main.cpp)
target_link_libraries(v2_room_backend PRIVATE project_v2)
apply_project_warnings(v2_room_backend)
