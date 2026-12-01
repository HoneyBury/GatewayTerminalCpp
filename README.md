# GatewayTerminalCpp

GatewayTerminalCpp 是面向实时业务的 C++20 网关。TCP Gateway 连接登录、房间、战斗、匹配和排行榜服务。

第一次拿到项目，可以按指南完成首次构建、找到对应源码并提交第一个 PR。 [新贡献者指南](CONTRIBUTING.md)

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

用 `ctest --preset release -L smoke` 快速验证进程内业务流程。用 `-L unit`、`-L integration` 或 `-L e2e` 选择其他测试。连接 Redis 的用例使用本机的 `127.0.0.1:6379`。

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

后端默认读取 [本地配置](config/environments/local/)。客户端接入见 [SDK README](sdk/README.md)，协议定义位于 [proto/v3](proto/v3/)。

迁移基线为 [BoostGateway `37d5dcd`](https://github.com/HoneyBury/boost_gateway/tree/37d5dcdc3211a4aed042903b81e60e02e750c21c)。历史发布和运维记录见 [BoostGateway](https://github.com/HoneyBury/boost_gateway)。
