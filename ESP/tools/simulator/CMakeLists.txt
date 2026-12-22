cmake_minimum_required(VERSION 3.16)
project(raven_simulator LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(COMPONENTS "${CMAKE_CURRENT_LIST_DIR}/../../components")
# Only the wire codec and framing are shared with the device; the simulator
# stays an external process so the TCP/ICD path under test is honest.
add_executable(raven_simulator
    src/main.cpp
    ${COMPONENTS}/raven_icd/src/device_protocol.cpp
    ${COMPONENTS}/raven_comms/src/length_framing.cpp)
target_include_directories(raven_simulator PRIVATE
    ${COMPONENTS}/raven_icd/include
    ${COMPONENTS}/raven_comms/include
    ${COMPONENTS}/raven_core/include)
if(MSVC)
    target_compile_options(raven_simulator PRIVATE /W4 /WX)
else()
    target_compile_options(raven_simulator PRIVATE -Wall -Wextra -Werror)
endif()
