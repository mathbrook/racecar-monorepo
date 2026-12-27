cmake_minimum_required(VERSION 3.22)
project(ksu_daq LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# One build per vehicle: its CAN definitions come from a ksu-can-<vehicle> package
# (nix/vehicle-can.nix), compiled in so the DBC and the schema can't disagree at runtime.
set(KSU_CAN_DIR "" CACHE PATH "Path to a ksu-can-<vehicle> package")
if(NOT KSU_CAN_DIR)
  message(FATAL_ERROR "Set KSU_CAN_DIR to a ksu-can-<vehicle> package (nix build .#ksu-can-<vehicle>)")
endif()

find_package(Protobuf CONFIG REQUIRED)
find_package(foxglove-sdk CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)
foxglove_sdk_add_cpp_library(foxglove_cpp TYPE STATIC)

add_compile_options(-Wall -Wextra)

# An OBJECT library, so the generated descriptors are linked in even where no code names
# a message type: the logger finds them by name in the generated pool.
add_library(ksu_can OBJECT ${KSU_CAN_DIR}/src/ksu_can.pb.cc
  ${KSU_CAN_DIR}/src/ksu_can_decode.cpp)
target_include_directories(ksu_can SYSTEM PUBLIC ${KSU_CAN_DIR}/include)
target_link_libraries(ksu_can PUBLIC protobuf::libprotobuf)

add_library(ksu_daq_core STATIC ksu_daq_core/src/args.cpp ksu_daq_core/src/signals.cpp)
target_include_directories(ksu_daq_core PUBLIC ksu_daq_core/include)

add_library(ksu_daq_comms STATIC ksu_daq_comms/src/socket_can.cpp ksu_daq_comms/src/chrony_sock.cpp
  ksu_daq_comms/src/onboard_link.cpp)
# The on-board links' packets (protocols/can codec/ksu_link.hpp, header-only)
target_include_directories(ksu_daq_comms PRIVATE ${KSU_CAN_DIR}/include)
target_include_directories(ksu_daq_comms PUBLIC ksu_daq_comms/include)
target_link_libraries(ksu_daq_comms PUBLIC spdlog::spdlog)

add_library(ksu_daq_logging STATIC ksu_daq_logging/src/logger.cpp ksu_daq_logging/src/recorder.cpp)
target_include_directories(ksu_daq_logging PUBLIC ksu_daq_logging/include)
target_link_libraries(ksu_daq_logging PUBLIC foxglove_cpp protobuf::libprotobuf spdlog::spdlog)

# kmslap's launch/traction controller: the VCU's own source (firmware/vcu/lib/vcu_control), built
# here as the VCU builds it, not a copy. The Pi's slip control runs it (slip_controller.hpp)
set(KSU_VCU_CONTROL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../firmware/vcu/lib/vcu_control" CACHE PATH
  "firmware/vcu/lib/vcu_control: the controller the VCU runs")
add_library(vcu_control STATIC ${KSU_VCU_CONTROL_DIR}/vcu_control.cpp)
target_include_directories(vcu_control PUBLIC ${KSU_VCU_CONTROL_DIR})

add_library(ksu_daq_control STATIC ksu_daq_control/src/pi_command.cpp ksu_daq_control/src/slip_controller.cpp
  ksu_daq_control/src/torque_vectoring.cpp ksu_daq_control/src/hub_torque_controller.cpp
  ksu_daq_control/src/small_qp.cpp ksu_daq_control/src/yaw_request.cpp)
target_include_directories(ksu_daq_control PUBLIC ksu_daq_control/include)
target_link_libraries(ksu_daq_control PUBLIC vcu_control ksu_daq_models PRIVATE ksu_can)

set(KSU_VEHICLE "unknown" CACHE STRING "Vehicle this build is for (protocols/can spec/cars.toml)")
set(KSU_DAQ_REV "unknown" CACHE STRING "ksu_daq revision, recorded in each MCAP file")
set(KSU_DBC_REV "unknown" CACHE STRING "protocols/can revision, recorded in each MCAP file")

add_executable(ksu_daq ksu_daq_app/main.cpp)
# ksu_autonomy_transport (below): the sim's clock in lockstep (--clock), for the big sim
target_link_libraries(ksu_daq PRIVATE ksu_daq_core ksu_daq_comms ksu_daq_logging ksu_can ksu_autonomy_transport
  ksu_autonomy_msgs)
target_compile_definitions(ksu_daq PRIVATE KSU_VEHICLE="${KSU_VEHICLE}" KSU_DAQ_REV="${KSU_DAQ_REV}"
  KSU_DBC_REV="${KSU_DBC_REV}")
install(TARGETS ksu_daq)

add_executable(ksu_daq_control_app ksu_daq_control_app/main.cpp)
set_target_properties(ksu_daq_control_app PROPERTIES OUTPUT_NAME ksu_daq_control)
target_link_libraries(ksu_daq_control_app PRIVATE ksu_daq_core ksu_daq_comms ksu_daq_control ksu_can spdlog::spdlog
  ksu_autonomy_transport ksu_autonomy_msgs)
target_compile_definitions(ksu_daq_control_app PRIVATE KSU_VEHICLE="${KSU_VEHICLE}"
  KSU_DAQ_SHARE_DIR="${CMAKE_INSTALL_PREFIX}/share")
install(TARGETS ksu_daq_control_app)

add_executable(ksu_daq_bms_sim ksu_daq_bms_sim_app/main.cpp)
target_link_libraries(ksu_daq_bms_sim PRIVATE ksu_daq_core ksu_daq_comms ksu_daq_models ksu_can ksu_autonomy_transport
  ksu_autonomy_msgs)
target_compile_definitions(ksu_daq_bms_sim PRIVATE KSU_VEHICLE="${KSU_VEHICLE}"
  KSU_DAQ_PARAMS_DIR="${CMAKE_INSTALL_PREFIX}/share/vehicle_params")
install(TARGETS ksu_daq_bms_sim)

include(CTest)

# The device models, shared with every simulation (sim/devices); their parity tests need daq's
# kmslap vectors and parameters
set(KSU_DEVICES_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../sim/devices" CACHE PATH "sim/devices: the device models")
set(KSU_DAQ_MODELS_DATA "${CMAKE_CURRENT_SOURCE_DIR}" CACHE PATH "")
add_subdirectory(${KSU_DEVICES_DIR} devices)

# The virtual car: kmslap's double-track model as it exports it (CasADi-generated C), built
# as kmslap builds it, without contracting a*b+c into FMAs, so it matches kmslap bit for bit
find_package(nlohmann_json CONFIG REQUIRED)
add_library(ksu_daq_plant_model STATIC plant/car_step_dti.c plant/car_step_amk.c)
target_include_directories(ksu_daq_plant_model PUBLIC plant)
# -O2 as kmslap compiles its reference (after the build type's flags, so it wins)
target_compile_options(ksu_daq_plant_model PRIVATE -O2 -ffp-contract=off -fno-fast-math -w)

add_library(ksu_daq_sim STATIC ksu_daq_sim/src/plant_model.cpp ksu_daq_sim/src/track.cpp ksu_daq_sim/src/gamepad.cpp
  ksu_daq_sim/src/plan_follower.cpp ksu_daq_sim/src/dv_hardware.cpp ksu_daq_sim/src/dv_score.cpp
  ksu_daq_sim/src/cone_sensor.cpp ksu_daq_sim/src/dv_fault.cpp ksu_daq_sim/src/state_sensors.cpp
  ksu_daq_sim/src/endurance_score.cpp)
find_package(tomlplusplus CONFIG REQUIRED)
target_include_directories(ksu_daq_sim PUBLIC ksu_daq_sim/include)
target_link_libraries(ksu_daq_sim PUBLIC ksu_daq_plant_model ksu_daq_models
  PRIVATE nlohmann_json::nlohmann_json tomlplusplus::tomlplusplus spdlog::spdlog)

# The stack's transport and messages (software/autonomy, protocols/autonomy), so the plant's cone
# sensors publish as the stack subscribes: built from its sources, not a copy. The messages are
# an OBJECT library so their descriptors are linked in wherever it is, as software/autonomy has it
set(KSU_AUTONOMY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../autonomy" CACHE PATH
  "software/autonomy: the stack's transport")
set(KSU_AUTONOMY_PROTO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../protocols/autonomy" CACHE PATH
  "protocols/autonomy: the stack's .proto files")
find_package(zenohc CONFIG REQUIRED)
find_package(zenohcxx CONFIG REQUIRED)
file(GLOB_RECURSE KSU_AUTONOMY_PROTOS CONFIGURE_DEPENDS ${KSU_AUTONOMY_PROTO_DIR}/*.proto)
add_library(ksu_autonomy_msgs OBJECT ${KSU_AUTONOMY_PROTOS})
target_link_libraries(ksu_autonomy_msgs PUBLIC protobuf::libprotobuf)
set(KSU_AUTONOMY_GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/autonomy_gen)
file(MAKE_DIRECTORY ${KSU_AUTONOMY_GEN_DIR})
target_include_directories(ksu_autonomy_msgs SYSTEM PUBLIC ${KSU_AUTONOMY_GEN_DIR})
protobuf_generate(TARGET ksu_autonomy_msgs LANGUAGE cpp IMPORT_DIRS ${KSU_AUTONOMY_PROTO_DIR}
  PROTOC_OUT_DIR ${KSU_AUTONOMY_GEN_DIR})
target_compile_options(ksu_autonomy_msgs PRIVATE -w)
# ...and its lockstep clock (lockstep.hpp), which the big sim's programs step on with --clock
add_library(ksu_autonomy_transport STATIC ${KSU_AUTONOMY_DIR}/src/transport.cpp ${KSU_AUTONOMY_DIR}/src/liveliness.cpp
  ${KSU_AUTONOMY_DIR}/src/lockstep.cpp)
target_include_directories(ksu_autonomy_transport PUBLIC ${KSU_AUTONOMY_DIR}/include)
target_link_libraries(ksu_autonomy_transport PUBLIC ksu_autonomy_msgs zenohcxx::zenohc protobuf::libprotobuf spdlog::spdlog)

add_executable(ksu_daq_plant ksu_daq_plant_app/main.cpp)
target_link_libraries(ksu_daq_plant PRIVATE ksu_daq_core ksu_daq_comms ksu_daq_models ksu_daq_sim ksu_can foxglove_cpp
  nlohmann_json::nlohmann_json spdlog::spdlog ksu_autonomy_transport ksu_autonomy_msgs)
target_compile_definitions(ksu_daq_plant PRIVATE KSU_VEHICLE="${KSU_VEHICLE}" KSU_DAQ_SHARE_DIR="${CMAKE_INSTALL_PREFIX}/share")
install(TARGETS ksu_daq_plant)

if(BUILD_TESTING)
  find_package(GTest CONFIG REQUIRED)
  include(GoogleTest)

  add_executable(foxglove_smoke tests/foxglove_smoke.cpp)
  target_link_libraries(foxglove_smoke PRIVATE ksu_can foxglove_cpp)
  add_test(NAME foxglove_smoke COMMAND foxglove_smoke ${CMAKE_CURRENT_BINARY_DIR}/smoke.mcap)

  add_executable(decode_test tests/decode_test.cpp)
  target_link_libraries(decode_test PRIVATE ksu_can GTest::gtest)
  add_test(NAME decode_test COMMAND decode_test ${KSU_CAN_DIR}/share/decode_vectors.txt)

  # The CAN codec (protocols/can) as built here, against the car's vectors: cantools' bytes
  add_executable(codec_test ${KSU_CAN_DIR}/src/test_codec.cpp)
  target_include_directories(codec_test PRIVATE ${KSU_CAN_DIR}/include)
  add_test(NAME codec_test COMMAND codec_test ${KSU_CAN_DIR}/share/codec_vectors.txt)

  add_executable(pi_command_test tests/pi_command_test.cpp)
  target_link_libraries(pi_command_test PRIVATE ksu_daq_control GTest::gtest_main)
  target_include_directories(pi_command_test PRIVATE ${KSU_CAN_DIR}/include)
  gtest_discover_tests(pi_command_test)

  add_executable(slip_controller_test tests/slip_controller_test.cpp)
  target_link_libraries(slip_controller_test PRIVATE ksu_daq_control ksu_can GTest::gtest_main)
  target_compile_definitions(slip_controller_test PRIVATE KSU_DAQ_DATA="${CMAKE_CURRENT_SOURCE_DIR}")
  target_include_directories(slip_controller_test PRIVATE ${KSU_CAN_DIR}/include)
  gtest_discover_tests(slip_controller_test)

  # Torque vectoring: parity with kmslap's controller (tests/vectors/torque_control_*), its limits, the frame
  add_executable(torque_vectoring_test tests/torque_vectoring_test.cpp)
  target_link_libraries(torque_vectoring_test PRIVATE ksu_daq_control ksu_can GTest::gtest_main)
  target_compile_definitions(torque_vectoring_test PRIVATE KSU_DAQ_DATA="${CMAKE_CURRENT_SOURCE_DIR}")
  target_include_directories(torque_vectoring_test PRIVATE ${KSU_CAN_DIR}/include)
  gtest_discover_tests(torque_vectoring_test)

  # The stack's yaw rate request (#445): fresh, in order, in range
  add_executable(yaw_request_test tests/yaw_request_test.cpp)
  target_link_libraries(yaw_request_test PRIVATE ksu_daq_control GTest::gtest_main)
  gtest_discover_tests(yaw_request_test)

  add_executable(plant_test tests/plant_test.cpp)
  target_link_libraries(plant_test PRIVATE ksu_daq_sim GTest::gtest_main)
  target_compile_definitions(plant_test PRIVATE KSU_DAQ_DATA="${CMAKE_CURRENT_SOURCE_DIR}")
  gtest_discover_tests(plant_test)

  add_executable(dv_hardware_test tests/dv_hardware_test.cpp)
  target_link_libraries(dv_hardware_test PRIVATE ksu_daq_sim GTest::gtest_main)
  gtest_discover_tests(dv_hardware_test)

  add_executable(dv_fault_test tests/dv_fault_test.cpp)
  target_link_libraries(dv_fault_test PRIVATE ksu_daq_sim GTest::gtest_main)
  gtest_discover_tests(dv_fault_test)

  add_executable(perception_fault_test tests/perception_fault_test.cpp)
  target_link_libraries(perception_fault_test PRIVATE ksu_daq_sim GTest::gtest_main)
  gtest_discover_tests(perception_fault_test)

  add_executable(dv_score_test tests/dv_score_test.cpp)
  target_link_libraries(dv_score_test PRIVATE ksu_daq_sim GTest::gtest_main)
  target_compile_definitions(dv_score_test PRIVATE KSU_DAQ_DATA="${CMAKE_CURRENT_SOURCE_DIR}")
  gtest_discover_tests(dv_score_test)

  add_executable(pack_feed_test tests/pack_feed_test.cpp)
  target_link_libraries(pack_feed_test PRIVATE ksu_daq_sim GTest::gtest_main)
  gtest_discover_tests(pack_feed_test)

  add_executable(endurance_score_test tests/endurance_score_test.cpp)
  target_link_libraries(endurance_score_test PRIVATE ksu_daq_sim GTest::gtest_main)
  gtest_discover_tests(endurance_score_test)

  add_executable(cone_sensor_test tests/cone_sensor_test.cpp)
  target_link_libraries(cone_sensor_test PRIVATE ksu_daq_sim GTest::gtest_main)
  target_compile_definitions(cone_sensor_test PRIVATE KSU_DAQ_DATA="${CMAKE_CURRENT_SOURCE_DIR}")
  gtest_discover_tests(cone_sensor_test)

  add_executable(state_sensors_test tests/state_sensors_test.cpp)
  target_link_libraries(state_sensors_test PRIVATE ksu_daq_sim GTest::gtest_main)
  target_compile_definitions(state_sensors_test PRIVATE KSU_DAQ_DATA="${CMAKE_CURRENT_SOURCE_DIR}")
  gtest_discover_tests(state_sensors_test)

  add_executable(cone_publisher_test tests/cone_publisher_test.cpp)
  target_link_libraries(cone_publisher_test PRIVATE ksu_daq_sim ksu_autonomy_transport ksu_autonomy_msgs
    GTest::gtest_main)
  gtest_discover_tests(cone_publisher_test)

  add_executable(socket_can_test tests/socket_can_test.cpp)
  target_link_libraries(socket_can_test PRIVATE ksu_daq_comms GTest::gtest_main)
  gtest_discover_tests(socket_can_test)
endif()
