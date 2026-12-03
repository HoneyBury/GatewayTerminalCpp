# 新贡献者指南

## 第一次构建

在 Ubuntu 22.04 或 24.04 的 x86-64 环境中克隆仓库。准备提交改动但没有仓库写权限时，先在 GitHub 上 Fork，再克隆自己的 Fork。

```bash
git clone https://github.com/HoneyBury/GatewayTerminalCpp.git
cd GatewayTerminalCpp
```

按项目 README 安装依赖，运行 Release 配置、构建和 CTest。Conan 负责准备 C++ 依赖。依赖图没有变化时，日常修改只需增量构建并运行相关测试。 [构建和测试](README.md#构建和测试)

首次构建完成后，可以单独运行进程内冒烟测试，观察登录、房间和战斗流程。

```bash
ctest --preset release -L smoke
```

如果配置时报找不到 `conan_toolchain.cmake`，先确认已在仓库根目录执行 Conan 安装命令，并核对依赖的构建类型与 CMake preset 一致。

## 从哪里读代码

| 想看什么 | 从这里开始 |
| --- | --- |
| Gateway 如何接收并处理请求 | [启动入口](examples/v2_gateway_demo/gateway_server_main.cpp) · [Gateway 实现](src/v2/gateway/) |
| 登录、房间、战斗、匹配和排行榜 | [后端实现](src/v2/) · [对应头文件](include/v2/) |
| 客户端如何连接和调用业务 | [SDK 和示例](sdk/README.md) |
| 如何添加和运行测试 | [单元测试](tests/v2/unit/) · [集成和多进程测试](tests/v2/integration/) |

## 第一个改动

从 Gateway 命令解析入手，可以一边看实现，一边对照已有测试。比如 `parse_room_ready_body` 接受 `true` 和 `false`，可以补一个用例验证大写 `TRUE` 被拒绝。 [解析实现](src/v2/gateway/gateway_command_parser.cpp) · [解析测试](tests/v2/unit/gateway_command_parser_test.cpp)

先用 `git switch -c my-first-change` 建分支。完成修改后，只构建单元测试目标并运行相关用例。

```bash
cmake --build --preset release --target project_v2_unit_tests --parallel 4
ctest --preset release -R '^V2GatewayCommandParserTest[.]'
```

## 分支、提交与合并

1. 从最新的 `main` 建立独立开发分支。提交前审阅完整 diff，并在本机完成适用的代码检查和回归测试。
2. 提交标题使用英文类型前缀和中文摘要，例如 `[bugfix] 保留排行榜补交记录供重启后恢复`。正文分为「改了什么（What）」「为什么改（Why）」「如何实现和验证（How）」，写明影响范围以及实际运行的命令和结果。
3. 验证通过后将开发分支合入 `main`，再推送 `main` 并查验 CI。通过 Fork 贡献时，推送开发分支并向 `main` 提交 PR，由维护者合并。CI 在 Ubuntu 22.04/GCC 11 和 Ubuntu 24.04/GCC 13 上验证 Release。 [CI 配置](.github/workflows/ci.yml)

## 同步文档

每个改动都检查受影响的文档，在同一分支更新已有页面。同一规则集中维护，其他页面通过链接引用。只有现有页面无法承载独立主题时才新建文档。命令、参数、默认值和示例以实际入口为准，提交前验证变更过的命令和链接。

| 改动涉及 | 同步核对 |
| --- | --- |
| 依赖、CMake preset、构建与测试入口 | [README](README.md#构建和测试) · [贡献指南](CONTRIBUTING.md) |
| 服务拓扑、协议、关键请求路径 | [架构与设计](docs/ARCHITECTURE.md) · [SDK 接入](sdk/README.md) |
| 配置、持久化、升级回滚和发布验收 | [单节点交付](docs/SINGLE_NODE.md) · [GitHub 发布](docs/RELEASE.md) |
| 新发布、已验证的运行环境和开发里程碑 | [开发进度](docs/STATUS.md) |

发行相关改动在发布说明中写清验证过的版本组合。开发进度记录对应提交或工作流链接，方便读者区分已发布版本和仓库中的变化。

## 代码质量标准

框架、工具和回归测试优先使用 C++，在现有 CMake 和 CTest 入口扩展。新增 Python 或其他维护脚本前，先确认现有构建、测试或工作流无法承载该职责。

提交前审阅接口职责、状态所有权、关闭顺序和错误处理。沿用现有设计边界，抽象应解决具体职责或重复逻辑。在锁与线程归属、协议兼容、资源释放、落盘和重试等关键位置用中文说明约束及原因。

C++ 文件名使用 `snake_case`，写明模块和职责，例如 `tcp_gateway_server.cpp` 或 `leaderboard_settlement_recovery_test.cpp`。重命名时在同一个 PR 修改 include、CMake 源文件列表、测试引用和文档链接。已安装头文件改名时保留旧路径的转发入口。

使用 clang-format 14。在 Ubuntu 上可安装 `clang-format-14`，然后从仓库根目录检查 C++ 文件。

```bash
git ls-files -z -- '*.cpp' '*.h' '*.hpp' '*.cc' '*.cxx' '*.hh' '*.ipp' |
  xargs -0 -r clang-format-14 --style=file --dry-run --Werror
```

修改 C++ 代码后，用项目告警选项分别构建 Debug 和 Release，要求零编译警告。准备对应模式的 Conan 依赖后运行以下命令。

```bash
cmake --preset debug -DENABLE_WARNINGS_AS_ERRORS=ON
cmake --build --preset debug --parallel 4
cmake --preset release -DENABLE_WARNINGS_AS_ERRORS=ON
cmake --build --preset release --parallel 4
```

在仓库根目录使用 Cppcheck 2.13.0 检查 Release 编译数据库。错误和警告必须通过检查。误报仅在对应位置抑制，并说明依据。生成的 Raft 头文件有 protobuf 版本检查，由实际编译验证。

```bash
cppcheck --project=build/release/compile_commands.json --std=c++20 \
  --library=googletest --enable=warning --error-exitcode=1 --inline-suppr \
  --suppress=preprocessorErrorDirective:build/release/generated/proto/raft.pb.h \
  --template=gcc --quiet -ibuild/ -j2
```

CI 另行报告风格、性能和可移植性诊断。审阅改动相关的诊断，确认问题后修复。

运行对应的单元测试，跨服务改动加跑集成和六进程 SDK 全流程。安装、协议、持久化或并发行为变动时复跑对应的安装消费者、兼容、恢复或 sanitizer 用例。可选功能使用相应构建选项验证。按需验证 SQLite 时，使用启用了 `with_sqlite=True` 的 Conan 工具链或系统 SQLite3 开发包。可用 `ctest --preset release -L security` 运行协议专项。 [测试入口](README.md#构建和测试)

## Redis 恢复测试

安装 `redis-server` 后，从仓库根目录运行以下命令。测试会在回环地址和临时数据目录上启动独立 Redis，覆盖进程重启、结算积压和恢复。安装包切换、已安装 Raft 和长稳用例各有额外的启动条件，见单节点交付说明。 [本机演练](docs/SINGLE_NODE.md#本机演练) · [发布包故障演练](docs/SINGLE_NODE.md#发布包故障演练)

```bash
cmake --preset release -DBOOST_TEST_REDIS=ON
cmake --build --preset release --target project_v2_multi_process_tests
ctest --preset release -R '^RedisRecoveryTest[.]'
```

## Battle 资源检查

准备 Release Conan 依赖后，在 Linux 上运行以下命令。CTest 用同一组测试验证 ASan、UBSan 和 LSan，包括 2,048 局循环、帧上限结束和回放持久化。GitHub Actions 的 Battle sanitizers 工作流也可手动运行。

```bash
cmake --preset sanitizers
cmake --build --preset sanitizers --parallel 2
ctest --preset sanitizers
```

## 单节点安装验收

按单节点交付说明安装基线和候选版本，使用 CTest 演练版本切换与 Redis 数据恢复。 [单节点交付说明](docs/SINGLE_NODE.md)

## GitHub 发布

Linux x86-64 包的候选验证、标签发布和下载校验见发布说明。 [GitHub 发布说明](docs/RELEASE.md)
