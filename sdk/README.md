# GatewayTerminalCpp SDK

## CMake 接入

按 [主 README](../README.md#本地运行) 安装项目。SDK 使用 C++20，在客户端项目中链接 `boost_gateway::sdk`。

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

- [C++ API](include/boost_gateway/sdk/client.h) · [Echo 示例](examples/echo_client/main.cpp) · [完整业务示例](examples/full_flow_client/main.cpp)
- [C ABI](include/boost_gateway/sdk/c_api.h) · [C# P/Invoke 绑定](csharp/SdkClient.cs)

在 GatewayTerminalCpp 仓库根目录运行 `ctest --test-dir build/release/sdk/tests --output-on-failure` 执行 SDK 测试。
