cmake_minimum_required(VERSION 3.22)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
project(pulsar_f405 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)

set(components "${CMAKE_CURRENT_SOURCE_DIR}/../../../components")
add_library(pulsar STATIC
    Bootstrap/node.cpp
    Activities/bench.cpp
    Services/preview.cpp
    Platform/uart_link.cpp
    ${components}/raven_core/src/inbox.cpp
    ${components}/raven_core/src/dispatcher.cpp
    ${components}/raven_core/src/executor.cpp
    ${components}/raven_icd/src/device_protocol.cpp
    ${components}/raven_comms/src/session.cpp
    ${components}/raven_comms/src/tx_component.cpp
    ${components}/raven_comms/src/uart_framing.cpp
    ${components}/raven_services/src/peer_contracts.cpp
    ${components}/raven_services/src/peer_service.cpp
    ${components}/raven_services/src/peer_state.cpp
    ${components}/raven_diagnostics/src/journal.cpp)
target_include_directories(pulsar PUBLIC .)
foreach(component raven_core raven_icd raven_comms raven_diagnostics raven_services)
    target_include_directories(pulsar PUBLIC ${components}/${component}/include)
endforeach()
if(MSVC)
    target_compile_options(pulsar PUBLIC /W4 /WX)
else()
    target_compile_options(pulsar PUBLIC -Wall -Wextra -Werror)
endif()

if(CMAKE_CROSSCOMPILING)
    enable_language(ASM)
    if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
        set(CMAKE_BUILD_TYPE MinSizeRel CACHE STRING "Firmware profile" FORCE)
    endif()
    include(Configuration/dependencies.cmake)
    set(port ${kernel_SOURCE_DIR}/portable/GCC/ARM_CM4F)
    set(st ${f4_SOURCE_DIR}/Source/Templates)
    add_library(board_config INTERFACE)
    target_compile_definitions(board_config INTERFACE STM32F405xx HSE_VALUE=8000000UL RAVEN_PLATFORM_MUTEX=1)
    target_include_directories(board_config INTERFACE Configuration Platform/include)
    target_include_directories(board_config SYSTEM INTERFACE
        ${kernel_SOURCE_DIR}/include ${port} ${f4_SOURCE_DIR}/Include ${cmsis_SOURCE_DIR}/CMSIS/Core/Include)
    target_compile_options(board_config INTERFACE -ffunction-sections -fdata-sections
        $<$<CONFIG:Debug>:-Og>
        "$<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions;-fno-rtti;-fno-threadsafe-statics;-fno-use-cxa-atexit>")
    target_link_libraries(pulsar PUBLIC board_config)

    add_library(board_support OBJECT
        ${st}/gcc/startup_stm32f405xx.s ${st}/system_stm32f4xx.c
        ${kernel_SOURCE_DIR}/tasks.c ${kernel_SOURCE_DIR}/queue.c
        ${kernel_SOURCE_DIR}/list.c ${port}/port.c)
    target_link_libraries(board_support PRIVATE board_config)

    add_executable(pulsar_f405.elf Platform/main.cpp Platform/usart3.cpp)
    target_link_libraries(pulsar_f405.elf PRIVATE pulsar board_support)
    set(ldscript ${CMAKE_CURRENT_SOURCE_DIR}/Configuration/stm32f405.ld)
    set_property(TARGET pulsar_f405.elf APPEND PROPERTY LINK_DEPENDS ${ldscript})
    target_link_options(pulsar_f405.elf PRIVATE -nostartfiles --specs=nano.specs --specs=nosys.specs
        -T${ldscript} -Wl,--gc-sections,-Map=pulsar_f405.map,--print-memory-usage,--fatal-warnings)
    add_custom_command(TARGET pulsar_f405.elf POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:pulsar_f405.elf> pulsar_f405.bin
        COMMAND ${CMAKE_OBJCOPY} -O ihex $<TARGET_FILE:pulsar_f405.elf> pulsar_f405.hex
        COMMAND arm-none-eabi-size $<TARGET_FILE:pulsar_f405.elf>
        BYPRODUCTS pulsar_f405.bin pulsar_f405.hex VERBATIM)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(pulsar PUBLIC Threads::Threads)
    enable_testing()
    add_executable(pulsar_model Model/main.cpp)
    target_link_libraries(pulsar_model PRIVATE pulsar)
    add_executable(pulsar_mc_fixture Tests/mc_pipe.cpp)
    target_link_libraries(pulsar_mc_fixture PRIVATE pulsar)
    add_test(NAME full_duplex COMMAND pulsar_model)
    foreach(test framing host)
        add_executable(${test}_test Tests/${test}.cpp)
        target_link_libraries(${test}_test PRIVATE pulsar)
        add_test(NAME ${test} COMMAND ${test}_test)
    endforeach()
endif()
