# GatewayTerminalCpp SDK

SDK 使用 C++20 提供 TCP 客户端。公共 C++ API 在 `include/boost_gateway/sdk/client.h`，C ABI 在 `include/boost_gateway/sdk/c_api.h`，C# P/Invoke 绑定在 `csharp/`。

构建主项目后，用 `ctest --preset release -L sdk` 运行 SDK 测试。在已启动的网关上，可用已安装的 `sdk_full_flow_client 127.0.0.1 9201` 验证连接、登录、匹配、房间、战斗、结算和排行榜。

## CMake 接入

将主项目的安装前缀加入消费方的 `CMAKE_PREFIX_PATH`。

```cmake
find_package(boost_gateway_sdk CONFIG REQUIRED)
target_link_libraries(my_client PRIVATE boost_gateway::sdk)
```

C++ 客户端示例位于 `examples/echo_client/` 和 `examples/full_flow_client/`。
