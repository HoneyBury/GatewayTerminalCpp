// 链接测试通过这一固定符号确认 v2 模块可用。
#include "v2/common/v2_bootstrap_marker.h"

namespace v2::common {

const char* module_marker() noexcept {
    return "v2-bootstrap";
}

} // namespace v2::common
