# GatewayTerminalCpp SDK

## CMake 接入

先安装项目，或解压 GitHub Release 安装包。SDK 使用 C++20，版本由 SDK 自己的构建配置维护。在客户端项目中，使用已导出的包名 `boost_gateway_sdk` 和目标 `boost_gateway::sdk`。 [项目安装](../README.md#本地运行) · [SDK 构建配置](CMakeLists.txt)

```cmake
find_package(boost_gateway_sdk CONFIG REQUIRED)
add_executable(my_client main.cpp)
target_compile_features(my_client PRIVATE cxx_std_20)
target_link_libraries(my_client PRIVATE boost_gateway::sdk)
```

配置客户端项目时，将 SDK 的安装前缀传给 CMake。

```bash
cmake -S . -B build -DCMAKE_PREFIX_PATH=/path/to/GatewayTerminalCpp/build/install
cmake --build build
```

## API 和示例

- [C++ API](include/boost_gateway/sdk/sdk_client.h) · [Echo 示例](examples/echo_client/sdk_echo_client_main.cpp) · [完整业务示例](examples/full_flow_client/sdk_full_flow_client_main.cpp)
- Linux 安装包的 `lib/libboost_gateway_sdk.so` 提供 C ABI。C# 绑定以 .NET 8 为目标，运行时需能加载与托管绑定版本一致的原生库。 [C ABI](include/boost_gateway/sdk/c_api.h) · [C# P/Invoke 绑定](csharp/SdkClient.cs) · [.NET 项目](csharp/SdkClient.csproj)

C++ 客户端使用 `#include <boost_gateway/sdk/sdk_client.h>`。已有代码仍可通过原头文件路径 `boost_gateway/sdk/client.h` 使用同一个接口。

### 使用外部令牌运行全流程

准备两个独立测试身份和各自的令牌文件，每份文件存放一个令牌。用户 ID 与签发的 `sub` 一致，令牌有效期覆盖运行和重连。客户端通过 TCP 连接 Gateway，在独立验收环境运行并使用独立榜单。

```bash
current/bin/sdk_full_flow_client 127.0.0.1 9201 --external-auth \
  "$alice_id" "$alice_token_file" "$bob_id" "$bob_token_file"
```

将主机和端口替换为验收环境的 Gateway 地址。省略 `--external-auth` 和其后参数时，客户端继续使用本地开发口令。外部令牌模式在登录及重连时核对 Gateway 返回的身份，文件和参数错误退出码为 2，业务验证错误退出码为 1。

## 验证

在仓库根目录完成 Release 构建后，运行 `ctest --preset release -L sdk` 执行 SDK 单元和集成测试。运行 `ctest --preset release -R SdkFullFlowWithAllBackends` 验证六进程业务流。启用 `BOOST_TEST_REDIS` 后运行 `ctest --preset release -R SdkFullFlowWithExternalTokens`，用临时 RS256 签发方和独立 Redis 验证外部令牌全流程。要验证安装后的 CMake 导出，可用指定安装前缀的独立消费者工程。 [消费者工程](../tests/install_consumer/CMakeLists.txt)
