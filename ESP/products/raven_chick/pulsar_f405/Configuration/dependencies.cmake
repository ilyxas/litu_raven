include(FetchContent)
# Kernel V11.2.0, CMSIS-Core 6.1.0, STM32F4 device headers v2.6.12.
# Only use the selected sources, not the upstream example projects.
function(raven_source name repo rev digest)
    FetchContent_Declare(${name}
        URL "https://codeload.github.com/${repo}/tar.gz/${rev}"
        URL_HASH SHA256=${digest}
        SOURCE_SUBDIR unused)
    FetchContent_MakeAvailable(${name})
    set(${name}_SOURCE_DIR "${${name}_SOURCE_DIR}" PARENT_SCOPE)
endfunction()
raven_source(kernel FreeRTOS/FreeRTOS-Kernel 0adc196d4bd52a2d91102b525b0aafc1e14a2386
    6af5d78e39a5237b63faaafdc31672c87b27b68e713e2a57d3528aa3a4c1cee8)
raven_source(cmsis ARM-software/CMSIS_6 b0bbb0423b278ca632cfe1474eb227961d835fd2
    a6b7e1dc74427025ba0b64c86530fbca4da6509b8d6ff4a74a7354d17b1775c4)
raven_source(f4 STMicroelectronics/cmsis-device-f4 8c79dcf2f1d866d139a5d66240083ae6194b6dd1
    8ce38285fbfb7ec9c4936c0b23a0c8f9e4e67ae7729e0b7d10f2aef9f4f9ae25)
