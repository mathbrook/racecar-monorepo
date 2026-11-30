cmake_minimum_required(VERSION 3.22)
project(ksu_autonomy LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(KSU_AUTONOMY_PROTO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../protocols/autonomy" CACHE PATH
  "protocols/autonomy: the stack's .proto files")
set(KSU_AUTONOMY_REV "unknown" CACHE STRING "This build's revision, in heartbeats and recordings")
option(KSU_AUTONOMY_WERROR "Warnings are errors" OFF)

find_package(Protobuf CONFIG REQUIRED)
find_package(cppzmq CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(LZ4 REQUIRED IMPORTED_TARGET liblz4)
pkg_check_modules(ZSTD REQUIRED IMPORTED_TARGET libzstd)
find_path(MCAP_INCLUDE_DIR mcap/mcap.hpp REQUIRED)

add_compile_options(-Wall -Wextra)
if(KSU_AUTONOMY_WERROR)
  add_compile_options(-Werror)
endif()

# The messages. An OBJECT library, so their descriptors are linked in wherever it is: the
# recorder finds a type by its name in the generated pool even if no code names it. Every
# program links it directly: through a static library, unreferenced objects get dropped.
file(GLOB_RECURSE KSU_AUTONOMY_PROTOS CONFIGURE_DEPENDS ${KSU_AUTONOMY_PROTO_DIR}/*.proto)
add_library(ksu_autonomy_msgs OBJECT ${KSU_AUTONOMY_PROTOS})
target_link_libraries(ksu_autonomy_msgs PUBLIC protobuf::libprotobuf)
set(KSU_AUTONOMY_GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/gen)
file(MAKE_DIRECTORY ${KSU_AUTONOMY_GEN_DIR})
target_include_directories(ksu_autonomy_msgs SYSTEM PUBLIC ${KSU_AUTONOMY_GEN_DIR})
protobuf_generate(TARGET ksu_autonomy_msgs LANGUAGE cpp IMPORT_DIRS ${KSU_AUTONOMY_PROTO_DIR}
  PROTOC_OUT_DIR ${KSU_AUTONOMY_GEN_DIR})
# Generated code isn't ours to warn about
target_compile_options(ksu_autonomy_msgs PRIVATE -w)

add_library(ksu_autonomy_core STATIC src/transport.cpp src/mcap_log.cpp src/args.cpp src/clock.cpp)
target_include_directories(ksu_autonomy_core PUBLIC include)
target_include_directories(ksu_autonomy_core SYSTEM PRIVATE ${MCAP_INCLUDE_DIR})
target_link_libraries(ksu_autonomy_core PUBLIC ksu_autonomy_msgs cppzmq protobuf::libprotobuf spdlog::spdlog
  PRIVATE PkgConfig::LZ4 PkgConfig::ZSTD)
target_compile_definitions(ksu_autonomy_core PRIVATE KSU_AUTONOMY_REV="${KSU_AUTONOMY_REV}")

add_executable(ksu_autonomy apps/stack.cpp)
target_link_libraries(ksu_autonomy PRIVATE ksu_autonomy_core ksu_autonomy_msgs)
target_compile_definitions(ksu_autonomy PRIVATE KSU_AUTONOMY_REV="${KSU_AUTONOMY_REV}")

add_executable(ksu_autonomy_record apps/record.cpp)
target_link_libraries(ksu_autonomy_record PRIVATE ksu_autonomy_core ksu_autonomy_msgs)

add_executable(ksu_autonomy_replay apps/replay.cpp)
target_link_libraries(ksu_autonomy_replay PRIVATE ksu_autonomy_core ksu_autonomy_msgs)

install(TARGETS ksu_autonomy ksu_autonomy_record ksu_autonomy_replay)

include(CTest)
if(BUILD_TESTING)
  find_package(GTest CONFIG REQUIRED)
  include(GoogleTest)

  add_executable(transport_test tests/transport_test.cpp)
  target_link_libraries(transport_test PRIVATE ksu_autonomy_core ksu_autonomy_msgs GTest::gtest_main)
  gtest_discover_tests(transport_test)

  add_executable(mcap_log_test tests/mcap_log_test.cpp)
  target_link_libraries(mcap_log_test PRIVATE ksu_autonomy_core ksu_autonomy_msgs GTest::gtest_main)
  gtest_discover_tests(mcap_log_test)

  # The binaries end to end: the stack's heartbeats recorded, replayed, recorded again
  add_test(NAME smoke COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/smoke.sh
    $<TARGET_FILE:ksu_autonomy> $<TARGET_FILE:ksu_autonomy_record> $<TARGET_FILE:ksu_autonomy_replay>)
  set_tests_properties(smoke PROPERTIES TIMEOUT 30)
endif()
