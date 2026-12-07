# 查找 C++ 代码生成所需的 protoc 与 grpc_cpp_plugin，同时核对链接库目标。
#
# 本模块提供以下函数。
#   find_grpc_cpp_plugin(<var>)   — 查找 grpc_cpp_plugin 可执行程序。
#   find_protoc(<var>)            — 查找 protoc 可执行程序。
#
# 优先使用官方 FindProtobuf 模块和 gRPC CONFIG 包提供的目标。
# 通过系统包管理器安装 gRPC 的环境也可以从 PATH
# 查找所需的可执行程序。
#
# 找到 gRPC 的 CMake 配置后，可使用以下目标。
#   gRPC::grpc++
#   gRPC::grpc
#   protobuf::protoc
#
# 在 CMakeLists.txt 中按以下方式使用。
#   find_package(gRPC CONFIG QUIET)
#   if(gRPC_FOUND)
#     include(cmake/FindGRPC.cmake)
#     find_grpc_cpp_plugin(GRPC_CPP_PLUGIN)
#     find_protoc(PROTOC)
#   endif()
#
# 成功时设置以下变量。
#   GRPC_FOUND          — gRPC 和 protoc 都可用时为 TRUE。
#   GRPC_CPP_PLUGIN     — grpc_cpp_plugin 的路径。
#   PROTOC              — protoc 的路径。
#   PROTOBUF_INCLUDE_DIR — --proto_path 使用的 protobuf 头文件目录。

# 防止重复包含。
if(DEFINED GRPC_FOUND_AND_INCLUDED)
  return()
endif()
set(GRPC_FOUND_AND_INCLUDED TRUE)

# -------------------------------------------------------------------
# 查找 grpc_cpp_plugin
# -------------------------------------------------------------------
function(find_grpc_cpp_plugin _out_var)
  if(TARGET gRPC::grpc_cpp_plugin)
    set(${_out_var} "$<TARGET_FILE:gRPC::grpc_cpp_plugin>" PARENT_SCOPE)
    return()
  endif()

  if(GRPC_CPP_PLUGIN)
    set(${_out_var} "${GRPC_CPP_PLUGIN}" PARENT_SCOPE)
    return()
  endif()

  # 没有预设目标或路径时，从 PATH 查找。
  find_program(GRPC_CPP_PLUGIN
    NAMES grpc_cpp_plugin
    DOC "Path to the gRPC C++ plugin for protoc"
  )

  if(GRPC_CPP_PLUGIN)
    set(${_out_var} "${GRPC_CPP_PLUGIN}" PARENT_SCOPE)
    message(STATUS "FindGRPC: grpc_cpp_plugin found at ${GRPC_CPP_PLUGIN}")
  else()
    message(WARNING "FindGRPC: grpc_cpp_plugin not found. "
                    "Set GRPC_CPP_PLUGIN or install gRPC via vcpkg/conan.")
    set(${_out_var} "" PARENT_SCOPE)
  endif()
endfunction()

# -------------------------------------------------------------------
# 查找 protoc
# -------------------------------------------------------------------
function(find_protoc _out_var)
  if(TARGET protobuf::protoc)
    # 部分 Conan protobuf 构建模块先查找 PATH，再查找本包目录。
    # 目标因此可能指向系统的 protoc。这里指定 Conan 包内的 protoc，
    # 以保持生成代码与 Conan protobuf 运行库的 ABI 兼容。
    if(DEFINED protobuf_PACKAGE_FOLDER_RELEASE AND
       EXISTS "${protobuf_PACKAGE_FOLDER_RELEASE}/bin/protoc")
      set_property(TARGET protobuf::protoc PROPERTY IMPORTED_LOCATION
        "${protobuf_PACKAGE_FOLDER_RELEASE}/bin/protoc")
    endif()
    set(${_out_var} "$<TARGET_FILE:protobuf::protoc>" PARENT_SCOPE)
    return()
  endif()

  if(PROTOC)
    set(${_out_var} "${PROTOC}" PARENT_SCOPE)
    return()
  endif()

  find_program(PROTOC
    NAMES protoc
    DOC "Path to the protobuf compiler (protoc)"
  )

  if(PROTOC)
    set(${_out_var} "${PROTOC}" PARENT_SCOPE)
    message(STATUS "FindGRPC: protoc found at ${PROTOC}")
  else()
    message(WARNING "FindGRPC: protoc not found. "
                    "Set PROTOC or install protobuf via vcpkg/conan.")
    set(${_out_var} "" PARENT_SCOPE)
  endif()
endfunction()

# -------------------------------------------------------------------
# 确保已设置 PROTOBUF_INCLUDE_DIR
# -------------------------------------------------------------------
if(NOT PROTOBUF_INCLUDE_DIR)
  if(TARGET protobuf::libprotobuf)
    get_target_property(_inc protobuf::libprotobuf INTERFACE_INCLUDE_DIRECTORIES)
    if(_inc)
      set(PROTOBUF_INCLUDE_DIR "${_inc}" CACHE PATH "Protobuf include directory")
    endif()
  endif()
endif()

if(NOT PROTOBUF_INCLUDE_DIR)
  # 检查常见的安装目录
  foreach(_dir
      "${CMAKE_SOURCE_DIR}/third_party/protobuf/src"
      "/usr/local/include"
      "/usr/include"
      "$ENV{VCPKG_ROOT}/installed/$ENV{VCPKG_TARGET_TRIPLET}/include"
    )
    if(EXISTS "${_dir}/google/protobuf/descriptor.proto")
      set(PROTOBUF_INCLUDE_DIR "${_dir}" CACHE PATH "Protobuf include directory")
      break()
    endif()
  endforeach()
endif()

if(PROTOBUF_INCLUDE_DIR)
  message(STATUS "FindGRPC: PROTOBUF_INCLUDE_DIR = ${PROTOBUF_INCLUDE_DIR}")
endif()

# -------------------------------------------------------------------
# 输出探测结果
# -------------------------------------------------------------------
if(TARGET gRPC::grpc++ AND TARGET protobuf::libprotobuf AND PROTOC AND GRPC_CPP_PLUGIN)
  set(GRPC_FOUND TRUE PARENT_SCOPE)
  message(STATUS "FindGRPC: gRPC C++ stack fully resolved")
else()
  message(STATUS "FindGRPC: gRPC C++ stack partially resolved "
                 "(set BOOST_BUILD_GRPC=OFF or install missing components)")
endif()
