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

## 验证

在仓库根目录完成 Release 构建后，运行 `ctest --preset release -L sdk` 执行 SDK 单元和集成测试。运行 `ctest --preset release -R SdkFullFlowWithAllBackends` 验证六进程业务流。要验证安装后的 CMake 导出，可用指定安装前缀的独立消费者工程。 [消费者工程](../tests/install_consumer/CMakeLists.txt)
