# Redis 连接、连接池、排行榜和事件库共同编入 v3 持久化实现。
target_sources(project_v3
    PRIVATE
        redis_client.cpp
        redis_event_store.cpp
        redis_leaderboard.cpp
        redis_connection_pool.cpp
)
