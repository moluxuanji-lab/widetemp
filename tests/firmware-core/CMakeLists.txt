cmake_minimum_required(VERSION 3.16)
project(widetemp_firmware_core LANGUAGES C)
enable_testing()

set(app "${CMAKE_CURRENT_LIST_DIR}/../../lince_FireExitingGuisherController/applications")

# A reduced storage array cannot hold the eight slots accepted on the wire.
include(CheckCSourceCompiles)
set(CMAKE_REQUIRED_INCLUDES "${app}")
set(CMAKE_REQUIRED_DEFINITIONS -DDETECTOR_DEF_NUM=4)
check_c_source_compiles("#include <stdint.h>
#include \"config.h\"
int main(void) { return 0; }" DETECTOR_SHORT_STORAGE_ACCEPTED)
if(DETECTOR_SHORT_STORAGE_ACCEPTED)
    message(FATAL_ERROR "Firmware accepted four storage slots for an eight-slot configuration")
endif()
unset(CMAKE_REQUIRED_DEFINITIONS)
unset(CMAKE_REQUIRED_INCLUDES)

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
