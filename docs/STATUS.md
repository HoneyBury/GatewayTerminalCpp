# 开发进度

当前正式版本为 `v3.6.11`，Linux x86-64 安装包来自提交 `c548916`。发布工作流通过候选包校验、已安装 SDK 消费者测试、六进程业务流、单节点升级回滚及 Redis 恢复用例，以及 Battle sanitizer 专项。 [正式发布](https://github.com/HoneyBury/GatewayTerminalCpp/releases/tag/v3.6.11) · [候选包验收](https://github.com/HoneyBury/GatewayTerminalCpp/actions/runs/46839384858)

## 已完成

| 工作 | 当前进度 |
| --- | --- |
| 迁移 C++ 项目 | C++ 框架、C++ SDK、C ABI、示例、协议和原生测试已迁入。使用 Conan 准备依赖，CMake 构建和安装，CTest 运行测试。 [构建入口](../README.md#构建和测试) |
| 日常开发与贡献 | Release 和 Debug 均有 CMake 预设。新贡献者指南覆盖首次构建、源码导航、单个测试及 PR 流程。Ninja 和 CLion 配套 CTest 的配置说明已补齐。 [预设](../CMakePresets.json) · [新贡献者指南](../CONTRIBUTING.md) |
| 六进程业务验证 | `SdkFullFlowWithAllBackends` 由 CTest 启动 Gateway 与五个后端，并运行 C++ SDK 客户端。覆盖登录、匹配、房间、战斗、结算、排行榜与重连。重登失败或返回用户身份不匹配时，客户端返回失败。 [端到端用例](../tests/v2/integration/gateway_business_flow_test.cpp) · [SDK 全流程客户端](../sdk/examples/full_flow_client/sdk_full_flow_client_main.cpp) |
| 持久化与恢复 | Gateway 磁盘补交覆盖进程重启、后端故障、积压观测与永久拒绝归档。进行中的战斗支持会话重连。Raft 排行榜可以按配置启用结算日志。 [交付与恢复操作](SINGLE_NODE.md) |
| CI | `main` 的 push 和 PR 运行 Ubuntu 22.04/GCC 11、Ubuntu 24.04/GCC 13 的 Release 构建、CTest、安装、已安装 SDK 消费者和 Gateway 冒烟及跨进程业务流。 [工作流](../.github/workflows/ci.yml) |

## 验证范围

- 默认构建走 TCP，包含 Raft protobuf codec。gRPC、SQLite、性能专项和 fuzz 有独立构建选项。新增功能的验证应使用对应选项和环境。 [构建选项](../CMakeLists.txt) · [测试目标](../tests/CMakeLists.txt) · [fuzz 目标](../tests/fuzz/CMakeLists.txt)
- 默认六进程用例使用内存排行榜。Redis 单测依赖回环地址的 Redis，启用 `BOOST_TEST_REDIS` 后的恢复用例会启动临时实例。后端 TLS 集成用例需要测试证书。 [进程测试配置](../tests/v2/integration/gateway_process_test_fixture.cpp) · [Redis 单测](../tests/v2/unit/redis_persistence_test.cpp) · [后端路由测试](../tests/v2/integration/backend_routing_test.cpp)
- 候选包增加 Room 独立重启、TCP 和结算队列容量、RS256 登录和 Gateway 经 Raft 换主补交验证。混合版本 Raft 滚动演练和结算长稳测试可按需运行。生产部署与回滚需要在目标环境验收。 [发布包故障演练](SINGLE_NODE.md#发布包故障演练)
- 网关状态回收修复后的一小时复测完成 7,961 场对局。第 1 至第 60 分钟 Gateway RSS 保持在 8,692–8,708 KiB，三次结算积压均在 660 ms 内清空。已核对 15,922 个 Redis 结算键。 [修复前后对照](SINGLE_NODE.md#修复后一小时复测)
- 单节点本地隔离演练已覆盖进程托管、RS256 鉴权、带积压回滚和双目录恢复。实际预生产目标及身份服务待接入。 [预生产验收记录](PREPRODUCTION.md)

## 后续工作

1. 由一位新贡献者按 README 从全新克隆开始，完成依赖安装、CLion Debug 调试和首个小 PR，记录实际遇到的卡点。 [新贡献者指南](../CONTRIBUTING.md)
2. 根据协作者反馈和实际使用需求选择下一项 C++ 改动。以相关单测或集成用例验证变更，涉及跨服务行为时复跑 SDK 全流程。 [架构与设计](ARCHITECTURE.md) · [测试入口](../README.md#构建和测试)
3. 当新仓库承担部署时，在目标环境验收安装产物、启动过程和版本回滚，记录验证的提交和环境。
