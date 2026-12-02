# 协议安全测试单独注册，覆盖网络层编解码和输入边界。
option(BOOST_BUILD_SECURITY_TESTS "Build protocol security tests" ON)
if(NOT BOOST_BUILD_SECURITY_TESTS)
    return()
endif()

add_executable(security_tests protocol_security_test.cpp)
target_link_libraries(security_tests PRIVATE project_net GTest::gtest_main)
apply_project_warnings(security_tests)

include(GoogleTest)
gtest_discover_tests(security_tests
    PROPERTIES LABELS "security"
    DISCOVERY_TIMEOUT ${PROJECT_GTEST_DISCOVERY_TIMEOUT}
    DISCOVERY_MODE POST_BUILD
)
