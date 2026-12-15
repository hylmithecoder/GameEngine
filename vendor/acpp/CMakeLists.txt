cmake_minimum_required(VERSION 3.23)
project(acpp VERSION 0.2.0 LANGUAGES CXX)

option(ACP_BUILD_EXAMPLES "Build the example client and agent" OFF)
option(ACP_BUILD_TESTS "Build the tests (ctest)" OFF)

if(NOT TARGET nlohmann_json::nlohmann_json)
    find_package(nlohmann_json CONFIG REQUIRED)
endif()
find_package(Threads REQUIRED)

add_library(acp STATIC
    src/agent.cpp
    src/connection.cpp
    src/jsonrpc.cpp
    src/log.cpp
    src/transport.cpp
    src/types.cpp
)
add_library(acp::acp ALIAS acp)
target_compile_features(acp PUBLIC cxx_std_20)
target_include_directories(acp PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(acp PUBLIC nlohmann_json::nlohmann_json Threads::Threads)

if(ACP_BUILD_EXAMPLES OR ACP_BUILD_TESTS)
    add_executable(acp-echo-agent examples/echo_agent.cpp)
    target_link_libraries(acp-echo-agent PRIVATE acp::acp)
endif()
if(ACP_BUILD_EXAMPLES)
    add_executable(acp-chat examples/chat.cpp)
    target_link_libraries(acp-chat PRIVATE acp::acp)
endif()

if(ACP_BUILD_TESTS)
    enable_testing()
    add_executable(acp-types-test tests/types_roundtrip.cpp)
    target_link_libraries(acp-types-test PRIVATE acp::acp)
    add_test(NAME acp-types COMMAND acp-types-test)
    add_executable(acp-roundtrip-test tests/roundtrip.cpp)
    target_link_libraries(acp-roundtrip-test PRIVATE acp::acp)
    add_test(NAME acp-roundtrip COMMAND acp-roundtrip-test $<TARGET_FILE:acp-echo-agent>)
endif()
