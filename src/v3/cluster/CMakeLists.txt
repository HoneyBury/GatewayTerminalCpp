# 集群路由、Raft 共识与编解码及远程 Actor 在此登记到 v3 库。
target_sources(project_v3
    PRIVATE
        cluster_router.cpp
        raft_node.cpp
        raft_command_codec.cpp
        raft_state_codec.cpp
        raft_wire_codec.cpp
        remote_actor.cpp
)
