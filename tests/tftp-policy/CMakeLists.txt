cmake_minimum_required(VERSION 3.16)
project(widetemp_tftp_policy LANGUAGES C)
enable_testing()

set(app "${CMAKE_CURRENT_LIST_DIR}/../../lince_FireExitingGuisherController/applications")

add_executable(widetemp_tftp_policy_test
    "${app}/tftp_policy.c"
    tftp_policy_test.c
)
target_include_directories(widetemp_tftp_policy_test PRIVATE "${app}")
set_target_properties(widetemp_tftp_policy_test PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED YES
    C_EXTENSIONS NO
)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(widetemp_tftp_policy_test PRIVATE -Wall -Wextra -Werror)
endif()

add_test(NAME widetemp_tftp_policy COMMAND widetemp_tftp_policy_test)

if(UNIX)
    add_executable(widetemp_wrq_retry_test wrq_retry_test.c)
    target_include_directories(widetemp_wrq_retry_test PRIVATE
        "${app}/../packages/netutils-latest/tftp")
    add_test(NAME widetemp_wrq_retry COMMAND widetemp_wrq_retry_test)
endif()
