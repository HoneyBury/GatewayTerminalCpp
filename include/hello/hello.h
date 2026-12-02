// 最小库接口用于展示基本链接方式，可由示例程序直接调用。
#pragma once

#include <string>
#include <string_view>

namespace hello {

std::string make_message(std::string_view name);

} // namespace hello
