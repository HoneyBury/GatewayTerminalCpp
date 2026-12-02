// 示例库把问候字符串格式化封装在库内，入口只调用公共接口。
#include "hello/hello.h"

#include <fmt/core.h>

#include <string_view>

namespace hello {

std::string make_message(std::string_view name) {
    return fmt::format("Hello, {}!", name);
}

} // namespace hello
