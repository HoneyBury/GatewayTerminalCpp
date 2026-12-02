# GatewayTerminalCpp

GatewayTerminalCpp 是面向实时业务的 C++20 网关。TCP Gateway 连接登录、房间、战斗、匹配和排行榜服务。

第一次拿到项目，可以按指南完成首次构建、找到对应源码并提交第一个 PR。 [新贡献者指南](CONTRIBUTING.md)

了解组件、请求链路、设计模式和当前开发进度。 [架构与设计](docs/ARCHITECTURE.md) · [开发进度](docs/STATUS.md)

从 GitHub Release 下载的安装包可参考该 Release 链接的单节点交付说明。包根目录的 `RELEASE-METADATA.txt` 记录版本和完整构建提交。 [GitHub Releases](https://github.com/HoneyBury/GatewayTerminalCpp/releases)

## 构建和测试

需要 Ubuntu 22.04+ x86-64、CMake 3.22+、Ninja 和 Conan 2.8.1。在仓库根目录执行。Ubuntu 24.04 上可将下方的 GCC 11 软件包换成 GCC 13，并使用 `conan/profiles/linux-gcc-x64`。

```bash
sudo apt-get update
sudo apt-get install -y gcc-11 g++-11 cmake ninja-build python3-venv

python3 -m venv .venv
source .venv/bin/activate
pip install conan==2.8.1
conan remote update conancenter --url=https://center2.conan.io
```

确认 `ninja --version` 能输出版本。如果没有权限安装系统的 `ninja-build`，可以在已激活的 `.venv` 里运行 `pip install ninja`。安装依赖和后续构建都在能找到 Ninja 的终端执行。

```bash
conan install . --profile:all=conan/profiles/ubuntu-gcc11 \
  --lockfile=conan/locks/linux-gcc-x64-release-nogrpc-nosqlite.lock \
  --output-folder=build/conan --build=missing -c:a tools.build:jobs=4
```

依赖准备好后，用 CMake 和 CTest 构建与测试。CLion 等 IDE 可以直接选择 `release` preset。

```bash
cmake --preset release
cmake --build --preset release --parallel 4
ctest --preset release
```

如果构建目录由 CLion 配置，请在 CLion 中运行测试，或在终端使用与该 CMake 同目录的 `ctest`。例如，用 CLion 配置 `debug` 后，使用它自带的 CTest 执行 `ctest --preset debug`。混用其他版本的 CTest 可能导致测试发现报错。

用 `ctest --preset release -L smoke` 快速验证进程内业务流程。用 `-L unit`、`-L integration` 或 `-L e2e` 选择其他测试。Redis 单元测试连接 `127.0.0.1:6379`。多进程恢复测试需在配置时启用 `BOOST_TEST_REDIS`，用例会自行启动独立的 Redis。 [Redis 恢复测试](CONTRIBUTING.md#redis-恢复测试)

用 `ctest --preset release -R SdkFullFlowWithAllBackends` 自动启动六个本地进程并执行 C++ SDK 的完整业务流程。

Debug 构建在 Conan 命令中加入 `-s:h build_type=Debug`，将锁文件名中的 `release` 换成 `debug`，再使用 `debug` preset。

## 本地运行

在第一个终端从仓库根目录安装并启动 Gateway 和五个后端。按 Ctrl+C 结束本次运行并清理后端进程。

```bash
cmake --install build/release --prefix "$PWD/build/install"

(
  export BOOST_DISABLE_REDIS_AUTO_CONNECT=1
  backends=()
  trap 'kill "${backends[@]}" 2>/dev/null || true; wait' EXIT
  for service in login room battle match leaderboard; do
    "./build/install/bin/v2_${service}_backend" &
    backends+=("$!")
  done
  ./build/install/bin/v2_gateway_demo --io-cores 1 \
    --login-port 9202 --room-port 9302 --battle-port 9303 \
    --matchmaking-port 9304 --leaderboard-port 9305
)
```

等服务开始监听后，在第二个终端从仓库根目录验证完整业务流程。

```bash
./build/install/bin/sdk_full_flow_client 127.0.0.1 9201
```

从仓库根目录运行时，后端默认读取 `config/environments/local/`。Gateway 默认读取 `config/gateway.json`，监听端口由命令行参数决定。部署时显式指定配置与数据目录。 [单节点交付说明](docs/SINGLE_NODE.md) · [SDK 接入](sdk/README.md) · [协议定义](proto/v3/)

迁移基线为 [BoostGateway `37d5dcd`](https://github.com/HoneyBury/boost_gateway/tree/37d5dcdc3211a4aed042903b81e60e02e750c21c)。历史发布和运维记录见 [BoostGateway](https://github.com/HoneyBury/boost_gateway)。
