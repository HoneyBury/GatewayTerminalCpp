# 架构与设计

## 服务拓扑

C++ SDK 通过 TCP 连接 Gateway。Gateway 管理客户端会话并把业务请求转发给相应后端。下图对应 README 的六进程本地运行方式。 [启动命令](../README.md#本地运行)

```mermaid
flowchart LR
    SDK["C++ SDK"] <-->|TCP 客户端协议| Gateway["Gateway · 9201"]
    Gateway <-->|BackendEnvelope| Login["Login · 9202"]
    Gateway <-->|BackendEnvelope| Room["Room · 9302"]
    Gateway <-->|BackendEnvelope| Battle["Battle · 9303"]
    Gateway <-->|BackendEnvelope| Match["Matchmaking · 9304"]
    Gateway <-->|BackendEnvelope| Leaderboard["Leaderboard · 9305"]
    Leaderboard -.->|可选持久化| Redis["Redis"]
```

| 组件 | 职责 | 实现入口 |
| --- | --- | --- |
| SDK | 封装连接、请求响应、心跳和服务端推送 | [SdkClient](../sdk/include/boost_gateway/sdk/sdk_client.h) |
| Gateway | 接收连接，解析业务命令，执行限流和授权，路由请求并返回响应或推送 | [启动入口](../examples/v2_gateway_demo/gateway_server_main.cpp) · [Gateway 实现](../src/v2/gateway/) |
| Login | 处理登录、注册、令牌校验和登录会话 | [Login 服务](../src/v2/login/login_backend_service.cpp) |
| Room | 管理房间成员、房主和准备状态 | [Room 服务](../src/v2/room/room_backend_service.cpp) |
| Battle | 管理对局实例，处理输入、帧推进、结算与回放 | [Battle 服务](../src/v2/battle/battle_backend_service.cpp) |
| Matchmaking | 按模式和 MMR 排队并生成匹配结果 | [Matchmaking 服务](../src/v2/match/matchmaking_service.cpp) |
| Leaderboard | 处理成绩提交、排名和榜单查询 | [Leaderboard 服务](../src/v2/leaderboard/leaderboard_service.cpp) |

Gateway 的 TCP 监听端口由 `--port` 设置，默认为 `9201`。传入 `--http-port 9080` 可开启管理 HTTP，其中 `/health` 和 `/ready` 返回 JSON，`/metrics` 提供 Prometheus 文本指标。五个后端的本地端口来自各自的配置文件，Gateway 通过命令行接入后端，并可通过配置文件的 `backends` 段更新目标地址。 [Gateway 参数](../examples/v2_gateway_demo/gateway_server_main.cpp) · [管理 HTTP](../src/net/http_manager.cpp) · [本地配置](../config/environments/local/)

## 一次业务请求

1. SDK 编码带长度前缀的 TCP 帧。客户端帧的 `message_id` 标识操作，`request_id` 用于把响应与发出的请求关联。Gateway 的 I/O 会话解码数据，`DemoServer` 将业务包送入 Gateway 工作队列。TCP 入口可以直接返回心跳和 Echo。 [数据包格式](../include/net/packet_codec.h) · [SDK 请求实现](../sdk/src/sdk_client.cpp) · [DemoServer](../src/v2/gateway/tcp_gateway_server.cpp)
2. `SessionAdapter` 把入站包包装成 `ClientEnvelope` 并投递给 `GatewayActor`。Actor 应用限流策略，将消息转换为 `GatewayCommand`，按消息类型应用授权策略，再交给 `v2::gateway::Runtime`。以登录为例，配置 Login 后端时，Runtime 会把鉴权请求转交 Login 服务。 [会话适配](../src/v2/gateway/session_adapter.cpp) · [GatewayActor](../src/v2/gateway/gateway_actor.cpp) · [Runtime](../src/v2/gateway/gateway_runtime.cpp)
3. `GatewayServiceBridge` 选择目标后端，使用 `BackendConnection` 发送 `BackendEnvelope`。信封携带目标服务、消息类型、`correlation_id` 和业务负载。五个业务域的处理器通过 `envelope_adapter` 读取业务负载，并按请求编码选择响应编码。 [后端路由](../src/v2/gateway/gateway_service_bridge.cpp) · [信封定义](../include/v2/service/backend_envelope.h) · [编码适配](../src/v2/service/envelope_adapter.cpp)
4. Runtime 将处理结果交回会话写入端，Gateway 在对应的 I/O 核心向 SDK 发回数据。SDK 按 `request_id` 识别响应，收到推送时交给注册的回调。 [会话写回](../src/v2/gateway/tcp_gateway_server.cpp) · [SDK 请求与推送](../sdk/src/sdk_client.cpp)

客户端 TCP 帧和后端信封分别对应两个接口边界。修改消息号、字段或错误映射时，从对应的编解码、处理器和端到端用例一起核对。业务域及 Raft 的 schema 位于 `proto/v3/`。 [消息定义](../include/net/client_protocol_ids.h) · [后端帧编解码](../src/v2/service/backend_frame_codec.cpp) · [协议目录](../proto/v3/)

## 源码中的设计模式

| 模式 | 在项目中的实现 | 改代码时关注 |
| --- | --- | --- |
| Reactor 与 Actor | `AsioIoEngine` 按 I/O 核心运行 `io_context`，管理套接字和会话归属。`ActorSystem` 管理 Actor 的生命周期、邮箱和消息调度。 | 跨核心投递使用有界 MPSC 队列，多个生产者可投递给单个消费者。变更队列时核对满载拒绝、关闭与同一生产者的 FIFO 顺序。 [I/O 接口](../include/v2/io/io_engine.h) · [ActorSystem](../include/v2/runtime/actor_system.h) · [Mailbox](../include/v2/io/mailbox.h) |
| 适配器与策略 | `SessionAdapter` 转换会话数据和 Actor 消息，`envelope_adapter` 转换后端负载。`GatewayActor` 通过注入的限流与授权策略作出决策。 | 协议转换集中在适配层。修改访问策略时同时验证公开消息和需要授权的业务消息。 [SessionAdapter](../src/v2/gateway/session_adapter.cpp) · [GatewayActor](../src/v2/gateway/gateway_actor.cpp) |
| 插件与 ECS | `InstanceRuntime` 管理对局及玩家生命周期，通过 `InstancePlugin` 调用输入、Tick、快照、结算和重连逻辑。默认战斗插件使用 ECS 组织实体、组件和系统。 | 插件回调处于实例同步边界，应保持短小并避免阻塞或重入。需要并行执行的 ECS 系统通过依赖分阶段调度。 [实时运行时](../src/v2/realtime/instance_runtime.cpp) · [插件接口](../include/v2/realtime/instance_plugin.h) · [ECS 执行器](../include/v2/ecs/parallel_system_executor.h) |
| 连接池与熔断 | `GatewayServiceBridge` 复用后端连接，记录延迟及故障。`CircuitBreaker` 根据调用结果决定是否放行。 | 发送请求后收不到响应且请求未取消时，Bridge 尝试重连并重发一次。收到 `kRejected` 或 `kStorageUnavailable` 时，熔断器按传输成功处理。修改重试逻辑时核对有副作用的请求行为。 [后端路由](../src/v2/gateway/gateway_service_bridge.cpp) · [熔断器](../include/v2/service/circuit_breaker.h) |
| RAII | 测试中的 `ProcessGuard` 把子进程的退出状态和回收绑定到对象生命周期。六进程 SDK 测试使用它管理运行环境。 | 进程启动或 SDK 流程失败时，同样需要回收已启动的进程。 [测试进程管理](../tests/v2/integration/gateway_process_test_fixture.cpp) · [SDK 全流程测试](../tests/v2/integration/gateway_business_flow_test.cpp) |

## 数据与配置边界

- 本地六进程流程可使用内存排行榜。提供 Redis 配置后，Leaderboard 可接入 Redis 排行榜与事件存储。 [Leaderboard 启动入口](../examples/v2_leaderboard_backend/leaderboard_backend_main.cpp) · [Redis 持久化层](../src/v3/persistence/)
- 配置 Leaderboard 后，Gateway 先持久化自动结算。网关工作线程维护批次和游标，独立投递线程处理当前批次并归档永久拒绝。排行榜恢复可用后，投递沿用落盘时的幂等键。 [Gateway 结算实现](../src/v2/gateway/gateway_runtime_settlement.cpp) · [结算目录与恢复](SINGLE_NODE.md#结算目录)
- 独立 Room 为新对局生成带 `battle_` 前缀的 UUID，跨 Room 重启和实例保持唯一。Gateway 用对局编号区分结束通知，重放历史文件时沿用原幂等键。 [Room 对局分配](../src/v2/room/room_backend_service.cpp) · [Gateway 结算实现](../src/v2/gateway/gateway_runtime.cpp)
- Gateway 在 I/O 线程上限制业务包数量和正文累计字节，在业务线程上限制磁盘待补交记录。心跳与 Echo 保留 I/O 快路径，关闭通知和异步完成继续交给 Gateway 工作线程。 [Gateway 入队](../src/v2/gateway/tcp_gateway_server.cpp) · [部署限额](SINGLE_NODE.md#结算目录)
- Matchmaking 和 Leaderboard 可以配置 Raft。构建默认包含 Raft protobuf codec，发出 protobuf 消息还需要显式开启 writer，且节点健康、所有对端均已报告兼容版本。 [Raft 配置](../include/v3/cluster/raft_node.h) · [Writer 选择](../src/v3/cluster/raft_node.cpp)
- `include/` 和 `src/` 分别存放框架头文件与实现，`examples/` 装配可运行进程，`sdk/` 提供客户端 API 和实现，`tests/` 覆盖组件与跨进程行为。 [新贡献者指南](../CONTRIBUTING.md)
