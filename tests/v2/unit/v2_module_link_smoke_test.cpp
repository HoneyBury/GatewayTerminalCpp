// 从测试二进制调用模块标记，验证基础 v2 库已正确接入。
#include <gtest/gtest.h>

#include <string_view>

#include "v2/common/v2_bootstrap_marker.h"

TEST(V2BootstrapSmokeTest, ModuleMarkerIsAvailable) {
    EXPECT_EQ(std::string_view(v2::common::module_marker()), "v2-bootstrap");
}
