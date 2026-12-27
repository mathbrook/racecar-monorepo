cmake_minimum_required(VERSION 3.22)
project(ksu_autonomy LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(KSU_AUTONOMY_PROTO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../protocols/autonomy" CACHE PATH
  "protocols/autonomy: the stack's .proto files")
set(KSU_AUTONOMY_REV "unknown" CACHE STRING "This build's revision, in heartbeats and recordings")
option(KSU_AUTONOMY_WERROR "Warnings are errors" OFF)

find_package(Protobuf CONFIG REQUIRED)
find_package(zenohc CONFIG REQUIRED)
find_package(zenohcxx CONFIG REQUIRED)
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

add_library(ksu_autonomy_core STATIC src/transport.cpp src/mcap_log.cpp src/args.cpp src/clock.cpp src/liveliness.cpp src/lockstep.cpp)
target_include_directories(ksu_autonomy_core PUBLIC include)
target_include_directories(ksu_autonomy_core SYSTEM PRIVATE ${MCAP_INCLUDE_DIR})
target_link_libraries(ksu_autonomy_core PUBLIC ksu_autonomy_msgs zenohcxx::zenohc protobuf::libprotobuf spdlog::spdlog
  PRIVATE PkgConfig::LZ4 PkgConfig::ZSTD)
target_compile_definitions(ksu_autonomy_core PRIVATE KSU_AUTONOMY_REV="${KSU_AUTONOMY_REV}")

add_executable(ksu_autonomy apps/stack.cpp)
target_link_libraries(ksu_autonomy PRIVATE ksu_autonomy_core ksu_autonomy_msgs)
target_compile_definitions(ksu_autonomy PRIVATE KSU_AUTONOMY_REV="${KSU_AUTONOMY_REV}")

add_executable(ksu_autonomy_record apps/record.cpp)
target_link_libraries(ksu_autonomy_record PRIVATE ksu_autonomy_core ksu_autonomy_msgs)

add_executable(ksu_autonomy_replay apps/replay.cpp)
target_link_libraries(ksu_autonomy_replay PRIVATE ksu_autonomy_core ksu_autonomy_msgs)

# A program that can't speak Zenoh (the VCU's SIL) on the sim's clock, over two pipes
add_executable(ksu_autonomy_clock_pipe apps/clock_pipe.cpp)
target_link_libraries(ksu_autonomy_clock_pipe PRIVATE ksu_autonomy_core ksu_autonomy_msgs)

# The driver (AUTONOMY.md, step 2): software/daq's path follower on its lap plans, driving
# through the VCU on the DAQ bus. Built from daq's own sources, not a copy: the follower, the
# car's parameters, the track, and SocketCAN. And protocols/can's codec for the frames.
set(KSU_DAQ_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../daq" CACHE PATH
  "software/daq: the path follower, vehicle parameters, tracks, plans and SocketCAN")
set(KSU_DEVICES_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../sim/devices" CACHE PATH
  "sim/devices: the device models (here, the vehicle parameters)")
set(KSU_CAN_CODEC_DIR "" CACHE PATH "protocols/can's C++ codec (nix build ./protocols/can#codec)")
set(KSU_VEHICLE "rwd_emrax" CACHE STRING "The car: its CAN codec, lap plans and parameters")
if(NOT KSU_CAN_CODEC_DIR)
  message(FATAL_ERROR "Set KSU_CAN_CODEC_DIR (nix build ./protocols/can#codec)")
endif()
find_package(nlohmann_json CONFIG REQUIRED)
find_package(tomlplusplus CONFIG REQUIRED)

add_library(ksu_autonomy_daq STATIC
  ${KSU_DAQ_DIR}/ksu_daq_sim/src/plan_follower.cpp
  ${KSU_DAQ_DIR}/ksu_daq_sim/src/track.cpp
  ${KSU_DEVICES_DIR}/src/vehicle_params.cpp
  ${KSU_DAQ_DIR}/ksu_daq_comms/src/socket_can.cpp
  ${KSU_DAQ_DIR}/ksu_daq_comms/src/onboard_link.cpp)
# ...the on-board link's packets: protocols/can's codec (ksu_link.hpp)
target_include_directories(ksu_autonomy_daq PRIVATE ${KSU_CAN_CODEC_DIR}/include)
target_include_directories(ksu_autonomy_daq SYSTEM PUBLIC
  ${KSU_DAQ_DIR}/ksu_daq_sim/include ${KSU_DEVICES_DIR}/include ${KSU_DAQ_DIR}/ksu_daq_comms/include)
target_link_libraries(ksu_autonomy_daq PUBLIC spdlog::spdlog
  PRIVATE nlohmann_json::nlohmann_json tomlplusplus::tomlplusplus)
# daq's code, held to daq's standards
target_compile_options(ksu_autonomy_daq PRIVATE -w)

add_library(ksu_can_codec INTERFACE)
target_include_directories(ksu_can_codec SYSTEM INTERFACE
  ${KSU_CAN_CODEC_DIR}/include ${KSU_CAN_CODEC_DIR}/${KSU_VEHICLE})

# The state estimate: an extended Kalman filter, mherb/kalman (header-only, on Eigen)
find_package(Eigen3 REQUIRED)
find_path(KALMAN_INCLUDE_DIR kalman/ExtendedKalmanFilter.hpp REQUIRED)
add_library(ksu_autonomy_estimator STATIC src/state_estimator.cpp)
target_include_directories(ksu_autonomy_estimator PUBLIC include)
target_include_directories(ksu_autonomy_estimator SYSTEM PRIVATE ${KALMAN_INCLUDE_DIR})
target_link_libraries(ksu_autonomy_estimator PRIVATE Eigen3::Eigen)

# The map and the line: the cones the sensors report merged into landmarks, and the line down
# the middle of them
add_library(ksu_autonomy_mapping STATIC src/cone_mapper.cpp src/planner.cpp)
target_include_directories(ksu_autonomy_mapping PUBLIC include)

add_library(ksu_autonomy_driver_lib STATIC src/driver.cpp src/supervisor.cpp src/pacer.cpp src/regen_blend.cpp)
target_include_directories(ksu_autonomy_driver_lib PUBLIC include)
target_link_libraries(ksu_autonomy_driver_lib PUBLIC ksu_autonomy_daq ksu_autonomy_estimator ksu_autonomy_mapping
  PRIVATE nlohmann_json::nlohmann_json)

add_executable(ksu_autonomy_driver apps/driver.cpp)
target_link_libraries(ksu_autonomy_driver PRIVATE ksu_autonomy_core ksu_autonomy_msgs ksu_autonomy_driver_lib
  ksu_can_codec)
target_compile_definitions(ksu_autonomy_driver PRIVATE KSU_AUTONOMY_DATA_DIR="${KSU_DAQ_DIR}"
  KSU_VEHICLE="${KSU_VEHICLE}")

# The live node graph, from Zenoh's admin space and liveliness tokens
add_library(ksu_autonomy_graph_lib STATIC src/graph.cpp)
target_include_directories(ksu_autonomy_graph_lib PUBLIC include)
target_link_libraries(ksu_autonomy_graph_lib PUBLIC nlohmann_json::nlohmann_json spdlog::spdlog)

add_executable(ksu_autonomy_graph apps/graph.cpp)
target_link_libraries(ksu_autonomy_graph PRIVATE ksu_autonomy_core ksu_autonomy_msgs ksu_autonomy_graph_lib)

# Cones in the LiDAR's scans (sim/AUTONOMY.md step 4): PCL's RANSAC ground and Euclidean clusters.
# Optional: PCL is big (VTK, Qt), and the stack's default build (the Pi's, the Orin's) runs without it
# until a car carries the LiDAR. On in the sim's build (ksu-autonomy.nix withLidar, big-sim)
option(KSU_AUTONOMY_LIDAR "Build the LiDAR cone detector (needs PCL)" OFF)
if(KSU_AUTONOMY_LIDAR)
find_package(PCL REQUIRED COMPONENTS common search kdtree sample_consensus segmentation)
add_library(ksu_autonomy_lidar STATIC src/lidar_cones.cpp)
target_include_directories(ksu_autonomy_lidar PUBLIC include)
target_include_directories(ksu_autonomy_lidar SYSTEM PRIVATE ${PCL_INCLUDE_DIRS})
target_link_libraries(ksu_autonomy_lidar PRIVATE ${PCL_LIBRARIES})

add_executable(ksu_autonomy_lidar_cones apps/lidar_cones.cpp)
target_link_libraries(ksu_autonomy_lidar_cones PRIVATE ksu_autonomy_core ksu_autonomy_msgs ksu_autonomy_lidar)
install(TARGETS ksu_autonomy_lidar_cones)
endif()

# The sim's side: Gazebo's OS1 (sim/gazebo) on the transport, posed from the plant on the sim's clock
add_executable(ksu_autonomy_gz_lidar apps/gz_lidar.cpp)
target_link_libraries(ksu_autonomy_gz_lidar PRIVATE ksu_autonomy_core ksu_autonomy_msgs tomlplusplus::tomlplusplus)

install(TARGETS ksu_autonomy ksu_autonomy_record ksu_autonomy_replay ksu_autonomy_driver ksu_autonomy_clock_pipe
        ksu_autonomy_graph
        ksu_autonomy_gz_lidar)

include(CTest)
if(BUILD_TESTING)
  find_package(GTest CONFIG REQUIRED)
  include(GoogleTest)

  add_executable(transport_test tests/transport_test.cpp)
  target_link_libraries(transport_test PRIVATE ksu_autonomy_core ksu_autonomy_msgs GTest::gtest_main)
  gtest_discover_tests(transport_test)

  add_executable(lockstep_test tests/lockstep_test.cpp)
  target_link_libraries(lockstep_test PRIVATE ksu_autonomy_core ksu_autonomy_msgs GTest::gtest_main)
  gtest_discover_tests(lockstep_test)

  add_executable(supervisor_test tests/supervisor_test.cpp)
  target_link_libraries(supervisor_test PRIVATE ksu_autonomy_driver_lib GTest::gtest_main)
  gtest_discover_tests(supervisor_test)

  add_executable(liveliness_test tests/liveliness_test.cpp)
  target_link_libraries(liveliness_test PRIVATE ksu_autonomy_core ksu_autonomy_msgs GTest::gtest_main)
  gtest_discover_tests(liveliness_test)

  add_executable(graph_test tests/graph_test.cpp)
  target_link_libraries(graph_test PRIVATE ksu_autonomy_core ksu_autonomy_msgs ksu_autonomy_graph_lib GTest::gtest_main)
  gtest_discover_tests(graph_test)

  add_executable(mcap_log_test tests/mcap_log_test.cpp)
  target_link_libraries(mcap_log_test PRIVATE ksu_autonomy_core ksu_autonomy_msgs GTest::gtest_main)
  gtest_discover_tests(mcap_log_test)

  add_executable(driver_test tests/driver_test.cpp)
  target_link_libraries(driver_test PRIVATE ksu_autonomy_driver_lib GTest::gtest_main)
  target_compile_definitions(driver_test PRIVATE KSU_AUTONOMY_DATA_DIR="${KSU_DAQ_DIR}"
    KSU_VEHICLE="${KSU_VEHICLE}")
  gtest_discover_tests(driver_test)

  add_executable(pacer_test tests/pacer_test.cpp)
  target_link_libraries(pacer_test PRIVATE ksu_autonomy_driver_lib GTest::gtest_main)
  gtest_discover_tests(pacer_test)
  add_executable(regen_blend_test tests/regen_blend_test.cpp)
  target_link_libraries(regen_blend_test PRIVATE ksu_autonomy_driver_lib GTest::gtest_main)
  target_compile_definitions(regen_blend_test PRIVATE KSU_AUTONOMY_DATA_DIR="${KSU_DAQ_DIR}")
  gtest_discover_tests(regen_blend_test)

  add_executable(state_estimator_test tests/state_estimator_test.cpp)
  target_link_libraries(state_estimator_test PRIVATE ksu_autonomy_estimator GTest::gtest_main)
  gtest_discover_tests(state_estimator_test)

  if(KSU_AUTONOMY_LIDAR)
  # The detector on a scan Gazebo rendered (tests/data), against where the cones are
  add_executable(lidar_cones_test tests/lidar_cones_test.cpp)
  target_link_libraries(lidar_cones_test PRIVATE ksu_autonomy_lidar nlohmann_json::nlohmann_json GTest::gtest_main)
  target_compile_definitions(lidar_cones_test PRIVATE KSU_AUTONOMY_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
  gtest_discover_tests(lidar_cones_test)
  endif()

  add_executable(mapping_test tests/mapping_test.cpp)
  target_link_libraries(mapping_test PRIVATE ksu_autonomy_mapping GTest::gtest_main)
  gtest_discover_tests(mapping_test)

  add_executable(mapped_driver_test tests/mapped_driver_test.cpp)
  target_link_libraries(mapped_driver_test PRIVATE ksu_autonomy_driver_lib GTest::gtest_main)
  target_compile_definitions(mapped_driver_test PRIVATE KSU_AUTONOMY_DATA_DIR="${KSU_DAQ_DIR}"
    KSU_VEHICLE="${KSU_VEHICLE}")
  gtest_discover_tests(mapped_driver_test)

  # The binaries end to end: the stack's heartbeats recorded, replayed, recorded again
  add_test(NAME smoke COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/smoke.sh
    $<TARGET_FILE:ksu_autonomy> $<TARGET_FILE:ksu_autonomy_record> $<TARGET_FILE:ksu_autonomy_replay>)
  set_tests_properties(smoke PROPERTIES TIMEOUT 30)
endif()
