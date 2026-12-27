cmake_minimum_required(VERSION 3.22)
project(ksu_gz_pose_pipe LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(gz-sim8 REQUIRED)
find_package(gz-transport13 REQUIRED)
find_package(gz-plugin2 REQUIRED COMPONENTS register)

# The car posed from a pipe, its LiDAR's scans back down another (pose_pipe.cc)
add_library(ksu-gz-pose-pipe SHARED pose_pipe.cc)
target_link_libraries(ksu-gz-pose-pipe PRIVATE gz-sim8::gz-sim8 gz-transport13::gz-transport13
  gz-plugin2::register)
target_compile_options(ksu-gz-pose-pipe PRIVATE -Wall -Wextra)
install(TARGETS ksu-gz-pose-pipe LIBRARY DESTINATION lib)
