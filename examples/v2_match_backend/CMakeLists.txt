# 匹配服务可单独部署，同一入口设置节点和监听地址。
add_executable(v2_match_backend main.cpp)
target_link_libraries(v2_match_backend PRIVATE project_v2)
apply_project_warnings(v2_match_backend)
