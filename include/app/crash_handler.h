// 进程启动时注册崩溃处理，诊断输出目录由应用运行环境决定。
#pragma once

namespace app::crash {

void install_crash_handler();

} // namespace app::crash
