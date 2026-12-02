# 将单元、集成、冒烟与可选性能用例注册到同一套 CTest 入口。
set(PROJECT_GTEST_DISCOVERY_TIMEOUT 30)

add_subdirectory(v2)
add_subdirectory(security)

option(BOOST_BUILD_PERF_TESTS "Build performance benchmark tests" OFF)
if(BOOST_BUILD_PERF_TESTS)
    add_subdirectory(perf)
endif()

add_subdirectory(fuzz)

add_test(NAME Gateway.BusinessSmoke COMMAND v2_gateway_demo --script)
set_tests_properties(Gateway.BusinessSmoke PROPERTIES LABELS smoke TIMEOUT 30)
