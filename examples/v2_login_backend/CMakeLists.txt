# 独立登录进程复用服务库，通过自身配置选择认证行为。
add_executable(v2_login_backend main.cpp)
target_link_libraries(v2_login_backend PRIVATE project_v2)
apply_project_warnings(v2_login_backend)
