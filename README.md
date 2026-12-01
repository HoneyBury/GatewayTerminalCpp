# GatewayTerminalCpp

面向实时业务的 C++20 网关和服务端框架。TCP Gateway 连接登录、房间、战斗、匹配和排行榜后端。仓库包含 C++ SDK、C ABI、C# 绑定、协议定义、示例和原生测试。

迁移基线为 [BoostGateway `37d5dcd`](https://github.com/HoneyBury/boost_gateway/tree/37d5dcdc3211a4aed042903b81e60e02e750c21c)。历史发布和运维记录见 [BoostGateway](https://github.com/HoneyBury/boost_gateway)。

## Ubuntu 上构建

使用 Ubuntu 22.04 或更新版本的 x86-64 环境、CMake 3.22+、Ninja 和 Conan 2.8.1。Ubuntu 22.04 使用 GCC 11 的 `ubuntu-gcc11` profile，Ubuntu 24.04 可使用 GCC 13 的 `linux-gcc-x64` profile。

首次安装工具并准备 Release 依赖。以下命令适用于 Ubuntu 22.04，在仓库根目录执行。

```bash
sudo apt-get update
sudo apt-get install -y gcc-11 g++-11 cmake ninja-build python3-venv

python3 -m venv .venv
source .venv/bin/activate
pip install conan==2.8.1
conan remote update conancenter --url=https://center2.conan.io

conan install . --profile:all=conan/profiles/ubuntu-gcc11 \
  --lockfile=conan/locks/linux-gcc-x64-release-nogrpc-nosqlite.lock \
  --output-folder=build/conan --build=missing
```

依赖准备好后，日常使用 CMake 和 CTest。CLion 或其他 IDE 可以打开仓库根目录并选择同一个 CMake preset。

```bash
cmake --preset release
cmake --build --preset release --parallel 4
ctest --preset release
```

用 `ctest --preset release -L unit` 运行单元测试，或用 `-L integration`、`-L e2e`、`-L sdk` 选择其他测试。Debug 构建在 Conan 命令中加入 `-s:h build_type=Debug`，换用 `linux-gcc-x64-debug-nogrpc-nosqlite.lock`，然后使用 `debug` preset。

## 运行

进程内业务冒烟覆盖登录、房间、战斗和结算流程。

```bash
ctest --preset release -L smoke
cmake --install build/release --prefix "$PWD/build/install"
./build/install/bin/v2_gateway_demo --script
```

本地多进程验证可在仓库根目录运行以下命令。后端读取 `config/environments/local/`，Gateway 通过参数连接五个后端。结束后关闭这些示例进程。

```bash
for service in login room battle match leaderboard; do
  "./build/install/bin/v2_${service}_backend" &
done

./build/install/bin/v2_gateway_demo --io-cores 1 \
  --login-port 9202 --room-port 9302 --battle-port 9303 \
  --matchmaking-port 9304 --leaderboard-port 9305 &
```

等网关和后端就绪后，运行 `./build/install/bin/sdk_full_flow_client 127.0.0.1 9201`。

默认构建包含 TCP 和 Raft protobuf。gRPC 为可选配置。在独立构建目录中使用 `-o '&:with_grpc=True'` 和 `conan/locks/linux-gcc-x64-release-grpc-nosqlite.lock` 生成 Conan toolchain，再将其传给 CMake。gRPC TLS 测试使用系统的 `openssl` 命令生成测试证书。

C++ SDK 的接入方式见 [SDK README](sdk/README.md)。协议定义位于 `proto/v3/`。
