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
| Gateway 如何接收并处理请求 | [启动入口](examples/v2_gateway_demo/main.cpp) · [Gateway 实现](src/v2/gateway/) |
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

## 提交 PR

1. 用 `git diff` 检查改动，用仓库的 `.clang-format` 格式化改动过的 C++ 文件。
2. 如果 `origin` 指向自己的 Fork 或有写权限的主仓库，运行 `git push -u origin HEAD`。随后在 GitHub 上向 `HoneyBury/GatewayTerminalCpp` 的 `main` 提交 Pull Request。
3. 在 PR 中写清变更目的、影响范围以及实际运行的测试命令和结果。改动涉及 Gateway 与后端交互时，运行相关集成测试。涉及完整业务流程时，再运行端到端测试。 [测试命令](README.md#构建和测试)

仓库会在 PR 上运行 Ubuntu 22.04 和 24.04 的构建及 CTest。 [CI 配置](.github/workflows/ci.yml)


## 代码检查

使用 clang-format 14。在 Ubuntu 上可安装 `clang-format-14`，然后从仓库根目录检查 C++ 文件。

```bash
git ls-files -z -- '*.cpp' '*.h' '*.hpp' '*.cc' '*.cxx' '*.hh' '*.ipp' |
  xargs -0 -r clang-format-14 --style=file --dry-run --Werror
```

默认构建包含协议测试，可用 `ctest --preset release -L security` 单独运行。CI 在 Ubuntu 22.04 上检查格式，在 Ubuntu 24.04 上用 Cppcheck 2.13.0 分析 Release 编译数据库并输出诊断，诊断用于人工核对。

## Redis 恢复测试

安装 `redis-server` 后，从仓库根目录运行以下命令。测试会在回环地址和临时数据目录上启动独立 Redis，验证 Leaderboard 和 Redis 重启后，SDK 能重新登录并读写榜单。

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
