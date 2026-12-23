cmake_minimum_required(VERSION 3.16)
project(widetemp_config_store LANGUAGES C)
enable_testing()
set(fw "${CMAKE_CURRENT_LIST_DIR}/../../../lince_FireExitingGuisherController")
set(app "${fw}/applications")
set(fdb "${fw}/packages/FlashDB-latest")
add_executable(widetemp_config_shadow_test "${app}/config_store.c" config_shadow_test.c)
target_include_directories(widetemp_config_shadow_test PRIVATE "${app}")
set_target_properties(widetemp_config_shadow_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
add_test(NAME widetemp_config_shadow COMMAND widetemp_config_shadow_test)
if(UNIX OR MINGW)
    add_library(config_flashdb_host OBJECT
        "${app}/config_store.c" "${app}/config_store_flashdb.c"
        "${fdb}/src/fdb.c" "${fdb}/src/fdb_kvdb.c" "${fdb}/src/fdb_utils.c" "${fdb}/src/fdb_file.c")
    target_include_directories(config_flashdb_host PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" "${app}" "${fdb}/inc")
    target_compile_definitions(config_flashdb_host PUBLIC WIDETEMP_CONFIG_STORE_HOST_TEST)
    add_executable(widetemp_config_flashdb_test config_flashdb_test.c)
    target_link_libraries(widetemp_config_flashdb_test PRIVATE config_flashdb_host)
    add_test(NAME widetemp_config_flashdb COMMAND widetemp_config_flashdb_test)
    if((CMAKE_SYSTEM_NAME STREQUAL "Linux" OR MINGW) AND CMAKE_C_COMPILER_ID MATCHES "^(GNU|Clang)$")
        add_library(config_flashdb_fault_host OBJECT
            "${app}/config_store.c" "${app}/config_store_flashdb.c"
            "${fdb}/src/fdb.c" "${fdb}/src/fdb_kvdb.c" "${fdb}/src/fdb_utils.c" "${fdb}/src/fdb_file.c")
        target_include_directories(config_flashdb_fault_host PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" "${app}" "${fdb}/inc")
        target_compile_definitions(config_flashdb_fault_host PUBLIC WIDETEMP_CONFIG_STORE_HOST_TEST WIDETEMP_FLASHDB_FAULT_TEST)
        add_executable(widetemp_config_flashdb_fault_test config_flashdb_fault_test.c)
        target_link_libraries(widetemp_config_flashdb_fault_test PRIVATE config_flashdb_fault_host)
        target_link_options(widetemp_config_flashdb_fault_test PRIVATE
            -Wl,--wrap=fdb_kv_get_obj -Wl,--wrap=fdb_kv_set_blob -Wl,--wrap=fdb_blob_read
            -Wl,--wrap=_fdb_write_status -Wl,--wrap=_fdb_flash_read)
        add_test(NAME widetemp_config_flashdb_faults COMMAND widetemp_config_flashdb_fault_test --faults)
        add_test(NAME widetemp_config_flashdb_commit COMMAND widetemp_config_flashdb_fault_test --commit)

        find_package(Python3 3.8 COMPONENTS Interpreter)
        if(Python3_Interpreter_FOUND)
            add_executable(widetemp_config_restart_test config_restart_test.c)
            target_link_libraries(widetemp_config_restart_test PRIVATE config_flashdb_fault_host)
            target_link_options(widetemp_config_restart_test PRIVATE
                -Wl,--wrap=_fdb_write_status -Wl,--wrap=_fdb_file_write -Wl,--wrap=_fdb_file_erase)
            add_test(NAME widetemp_config_restart COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/restart_test.py" $<TARGET_FILE:widetemp_config_restart_test>)
            set_tests_properties(widetemp_config_restart PROPERTIES TIMEOUT 180)
            add_test(NAME widetemp_config_restart_full COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/restart_test.py" $<TARGET_FILE:widetemp_config_restart_test> --full)
            set_tests_properties(widetemp_config_restart_full PROPERTIES TIMEOUT 600)
        endif()
    endif()
endif()
