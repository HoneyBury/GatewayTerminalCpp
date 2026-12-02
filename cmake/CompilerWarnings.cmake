# 告警参数仅作用于当前目标，安装导出的 SDK 不会把告警设置传给调用方。
function(apply_project_warnings target_name)
    if(NOT ENABLE_WARNINGS)
        return()
    endif()

    target_compile_options(${target_name} PRIVATE -Wall -Wextra -Wpedantic)
endfunction()
