# 仅从指定前缀解析已安装的 SDK，用于验证导出目标与安装布局。
cmake_minimum_required(VERSION 3.22)
project(gateway_sdk_install_consumer LANGUAGES CXX)

enable_testing()
find_package(boost_gateway_sdk CONFIG REQUIRED PATHS "${CMAKE_PREFIX_PATH}" NO_DEFAULT_PATH)
add_executable(gateway_sdk_install_consumer installed_sdk_consumer_main.cpp)
target_compile_features(gateway_sdk_install_consumer PRIVATE cxx_std_20)
target_link_libraries(gateway_sdk_install_consumer PRIVATE boost_gateway::sdk)
add_test(NAME Sdk.InstalledCMakeConsumer COMMAND gateway_sdk_install_consumer)
