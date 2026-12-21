cmake_minimum_required(VERSION 3.16)
project(widetemp_firmware_core LANGUAGES C)
enable_testing()

set(app "${CMAKE_CURRENT_LIST_DIR}/../../lince_FireExitingGuisherController/applications")

add_executable(widetemp_firmware_core_test
    "${app}/fire_alarm_eval.c"
    "${app}/fire_logic.c"
    "${app}/status_logic.c"
    "${app}/bms_codec.c"
    firmware_core_test.c
)
target_include_directories(widetemp_firmware_core_test PRIVATE "${app}")
set_target_properties(widetemp_firmware_core_test PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED YES
    C_EXTENSIONS NO
)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(widetemp_firmware_core_test PRIVATE -Wall -Wextra -Werror)
endif()

add_test(NAME widetemp_firmware_core COMMAND widetemp_firmware_core_test)
