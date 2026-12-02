// 作为独立子进程触发受控崩溃，检查符号化记录能否定位函数。
#include <csignal>
#include <cstdlib>

__attribute__((noinline)) void controlled_crash_site() {
    std::raise(SIGSEGV);
}

int main() {
    controlled_crash_site();
    return EXIT_SUCCESS;
}
