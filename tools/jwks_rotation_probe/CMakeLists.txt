# 密钥轮换探针默认排除在全量目标之外，需要时按目标名构建。
add_executable(jwks_rotation_probe EXCLUDE_FROM_ALL jwks_rotation_probe_main.cpp)
target_link_libraries(jwks_rotation_probe
    PRIVATE
        project_v2
        nlohmann_json::nlohmann_json
)
apply_project_warnings(jwks_rotation_probe)
