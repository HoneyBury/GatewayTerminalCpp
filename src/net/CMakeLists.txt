# 会话与管理 HTTP 的实现编入网络库，共用应用库提供的日志配置。
target_sources(project_net
    PRIVATE
        http_manager.cpp
        tcp_session.cpp
)
