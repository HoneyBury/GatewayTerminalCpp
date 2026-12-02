// 为禁用 Boost 异常的构建提供 throw_exception 符号，断言失败时结束进程。
#include <boost/assert/source_location.hpp>
#include <boost/config.hpp>

#include <exception>
#include <stdexcept>

namespace boost {

void throw_exception(std::exception const& e) {
    throw e;
}

void throw_exception(std::exception const& e, boost::source_location const&) {
    throw e;
}

} // namespace boost
