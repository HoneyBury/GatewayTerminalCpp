# 告警参数仅作用于当前目标，安装导出的 SDK 不会把告警设置传给调用方。
function(apply_project_warnings target_name)
    if(ENABLE_WARNINGS OR ENABLE_WARNINGS_AS_ERRORS)
        target_compile_options(${target_name} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    if(ENABLE_WARNINGS_AS_ERRORS)
        target_compile_options(${target_name} PRIVATE -Werror)
    endif()
endfunction()
