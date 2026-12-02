# 配置、日志、崩溃处理和子进程监督共同编入应用基础库。
target_sources(project_app
    PRIVATE
        boost_exception_bridge.cpp
        application_config.cpp
        crash_handler.cpp
        logging.cpp
        process_supervisor.cpp
)
