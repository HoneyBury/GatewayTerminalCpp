# 集群与 Redis 实现共用 v3 库。Raft protobuf 选项控制生成代码的链接。
add_library(project_v3 STATIC)
target_include_directories(project_v3
    PUBLIC
        "${CMAKE_SOURCE_DIR}/include"
)
target_link_libraries(project_v3
    PUBLIC
        project_app
    PRIVATE
        $<IF:$<TARGET_EXISTS:hiredis::hiredis>,hiredis::hiredis,hiredis>
        OpenSSL::Crypto
)
if(BOOST_BUILD_RAFT_PROTOBUF)
    target_link_libraries(project_v3 PUBLIC project_raft_proto)
    target_compile_definitions(project_v3 PUBLIC BOOST_BUILD_RAFT_PROTOBUF)
endif()
apply_project_warnings(project_v3)

add_subdirectory(cluster)
add_subdirectory(persistence)
