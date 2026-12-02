cmake_minimum_required(VERSION 3.22)

project(GatewayTerminalCpp
    VERSION 3.6.10
    DESCRIPTION "GatewayTerminalCpp realtime service framework"
    LANGUAGES CXX
)

include(CTest)
include(GNUInstallDirs)

option(ENABLE_WARNINGS "Enable compiler warnings" ON)
option(BOOST_ENABLE_SANITIZERS "Instrument C++ targets with ASan and UBSan" OFF)
if(BOOST_ENABLE_SANITIZERS)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang)$")
        message(FATAL_ERROR "BOOST_ENABLE_SANITIZERS requires GCC or Clang on Linux")
    endif()
    add_compile_options(-O1 -g1 -fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()
option(ENABLE_TESTING "Build tests" ${BUILD_TESTING})
if(ENABLE_TESTING AND NOT BUILD_TESTING)
    enable_testing()
endif()
option(BOOST_BUILD_GRPC "Build gRPC support (requires protoc and grpc_cpp_plugin)" OFF)
option(BOOST_BUILD_RAFT_PROTOBUF "Build the internal Raft protobuf codec" ON)
option(BOOST_BUILD_SQLITE "Build SQLite-backed storage (requires sqlite3)" OFF)
set(BOOST_DEPENDENCY_PROVIDER "conan" CACHE STRING "Dependency provider: conan or fetchcontent")
set_property(CACHE BOOST_DEPENDENCY_PROVIDER PROPERTY STRINGS conan fetchcontent)
if(NOT BOOST_DEPENDENCY_PROVIDER STREQUAL "conan" AND
   NOT BOOST_DEPENDENCY_PROVIDER STREQUAL "fetchcontent")
  message(FATAL_ERROR
    "Unsupported BOOST_DEPENDENCY_PROVIDER=${BOOST_DEPENDENCY_PROVIDER}; "
    "expected conan or fetchcontent")
endif()

# Batch B: Auto-detect gRPC if available (does NOT enable the gRPC listener at runtime)
find_package(gRPC QUIET)
if(gRPC_FOUND AND NOT BOOST_BUILD_GRPC)
  message(STATUS "gRPC found — set BOOST_BUILD_GRPC=ON to compile gRPC gateway")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

include(cmake/Dependencies.cmake)
include(cmake/CompilerWarnings.cmake)

add_subdirectory(proto)
add_subdirectory(src)
add_subdirectory(sdk)
add_subdirectory(examples)
add_subdirectory(tools)
add_subdirectory(demo/games)

if(ENABLE_TESTING)
    add_subdirectory(tests)
endif()

install(DIRECTORY include/
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
)

install(TARGETS
    v2_gateway_demo
    v2_battle_backend
    v2_room_backend
    v2_login_backend
    v2_match_backend
    v2_leaderboard_backend
    v2_gateway_pressure
    v2_arch_benchmark
    v2_mailbox_benchmark
    sdk_echo_client
    sdk_full_flow_client
    example_hello_world
    echo_client
    raft_state_tool
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
)

install(DIRECTORY config/
    DESTINATION "${CMAKE_INSTALL_DATADIR}/${PROJECT_NAME}/config"
)

install(FILES
    README.md
    LICENSE
    DESTINATION "${CMAKE_INSTALL_DATADIR}/${PROJECT_NAME}"
)

# Conditionally install optional demo/example targets
if(TARGET tank_battle_demo)
    install(TARGETS tank_battle_demo RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
endif()
if(TARGET realtime_echo_plugin)
    install(TARGETS realtime_echo_plugin RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
endif()

# Release automation supplies the Git revision of the installed build.
if(DEFINED GATEWAY_RELEASE_REVISION)
    string(LENGTH "${GATEWAY_RELEASE_REVISION}" release_revision_length)
    if(NOT GATEWAY_RELEASE_REVISION MATCHES "^[0-9a-f]+$" OR
       NOT (release_revision_length EQUAL 40 OR release_revision_length EQUAL 64))
        message(FATAL_ERROR "GATEWAY_RELEASE_REVISION must be a full Git commit hash")
    endif()
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/RELEASE-METADATA.txt"
        CONTENT "version=${PROJECT_VERSION}\nrevision=${GATEWAY_RELEASE_REVISION}\n")
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/RELEASE-METADATA.txt" DESTINATION .)
endif()
