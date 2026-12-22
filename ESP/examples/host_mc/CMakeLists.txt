cmake_minimum_required(VERSION 3.16)
project(raven_host_mc LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(Threads REQUIRED)
set(COMPONENTS "${CMAKE_CURRENT_LIST_DIR}/../../components")
# The portable components are compiled as-is; only the platform seam in src/
# is host-specific. No ESP-IDF and no FreeRTOS stubs are involved.
add_executable(raven_host_mc
    src/main.cpp
    src/host_endpoint.cpp
    ${COMPONENTS}/raven_core/src/inbox.cpp
    ${COMPONENTS}/raven_core/src/dispatcher.cpp
    ${COMPONENTS}/raven_core/src/executor.cpp
    ${COMPONENTS}/raven_icd/src/device_protocol.cpp
    ${COMPONENTS}/raven_comms/src/length_framing.cpp
    ${COMPONENTS}/raven_comms/src/session.cpp
    ${COMPONENTS}/raven_comms/src/tx_component.cpp
    ${COMPONENTS}/raven_diagnostics/src/journal.cpp
    ${COMPONENTS}/raven_services/src/peer_contracts.cpp
    ${COMPONENTS}/raven_services/src/peer_state.cpp
    ${COMPONENTS}/raven_services/src/peer_service.cpp
    ${COMPONENTS}/raven_services/src/diagnostics_service.cpp)
foreach(component raven_core raven_icd raven_comms raven_diagnostics raven_services)
    target_include_directories(raven_host_mc PRIVATE ${COMPONENTS}/${component}/include)
endforeach()
target_link_libraries(raven_host_mc PRIVATE Threads::Threads)
if(MSVC)
    target_compile_options(raven_host_mc PRIVATE /W4 /WX)
else()
    target_compile_options(raven_host_mc PRIVATE -Wall -Wextra -Werror)
endif()
