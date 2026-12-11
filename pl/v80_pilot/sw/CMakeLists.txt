# V80 bandwidth pilot host. Configure with  cmake -DCYT_DIR=<Coyote checkout> <this dir>. Meow.
cmake_minimum_required(VERSION 3.16)
project(aieplace_v80_bw_pilot_sw)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_subdirectory(${CYT_DIR}/sw ${CMAKE_BINARY_DIR}/coyote)

add_executable(hbm_bandwidth src/main.cpp)
target_link_libraries(hbm_bandwidth PUBLIC Coyote)

find_package(Boost REQUIRED COMPONENTS program_options)
target_link_libraries(hbm_bandwidth PUBLIC Boost::program_options)
