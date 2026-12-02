# 运维工具共享 v3 的状态编解码，以便检查服务实际使用的磁盘格式。
add_executable(raft_state_tool raft_state_tool_main.cpp)
target_link_libraries(raft_state_tool PRIVATE project_v3 nlohmann_json::nlohmann_json)
apply_project_warnings(raft_state_tool)
