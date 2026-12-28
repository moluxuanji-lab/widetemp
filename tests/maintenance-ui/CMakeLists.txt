cmake_minimum_required(VERSION 3.16)
project(WidetempMaintenanceUiTest LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 REQUIRED COMPONENTS Widgets Network Test)
enable_testing()
set(APP "${CMAKE_CURRENT_SOURCE_DIR}/../../widetemp-desktop")
add_executable(maintenance_ui_test maintenance_ui_test.cpp
    "${APP}/deviceconfigdraft.cpp" "${APP}/deviceconfigdraftwidget.cpp"
    "${APP}/modbusuptimewidget.cpp" "${APP}/modbusuptimewidget.h"
    "${APP}/modbusmaintenanceclient.cpp" "${APP}/modbusmaintenanceclient.h"
    "${APP}/devicerestartbutton.cpp" "${APP}/devicerestartbutton.h"
    "${APP}/devicefactoryrestorebutton.cpp" "${APP}/devicefactoryrestorebutton.h"
    "${APP}/detectorpanel.cpp" "${APP}/detectorpanel.h"
    "${APP}/detectortelemetry.cpp" "${APP}/detectortelemetry.h")
target_include_directories(maintenance_ui_test PRIVATE "${APP}")
target_link_libraries(maintenance_ui_test PRIVATE Qt6::Widgets Qt6::Network Qt6::Test)
add_test(NAME maintenance_ui COMMAND maintenance_ui_test)

add_executable(combo_style_test combo_style_test.cpp "${APP}/fluent-icons.qrc")
set_target_properties(combo_style_test PROPERTIES AUTORCC ON)
target_include_directories(combo_style_test PRIVATE "${APP}")
target_link_libraries(combo_style_test PRIVATE Qt6::Widgets Qt6::Test)
add_test(NAME combo_style COMMAND combo_style_test)

add_executable(desktop_ux_test desktop_ux_test.cpp
    "${APP}/cansenderwidget.cpp" "${APP}/cansenderwidget.h" "${APP}/cansenderwidget.ui"
    "${APP}/cansender.cpp" "${APP}/cansender.h"
    "${APP}/canbus.cpp" "${APP}/canbus.h"
    "${APP}/configmanager.cpp" "${APP}/configmanager.h"
    "${APP}/stylehelper.cpp" "${APP}/stylehelper.h"
    "${APP}/fluent-icons.qrc")
set_target_properties(desktop_ux_test PROPERTIES AUTOUIC ON AUTORCC ON)
target_include_directories(desktop_ux_test PRIVATE "${APP}")
target_link_libraries(desktop_ux_test PRIVATE
    Qt6::Widgets Qt6::Network Qt6::Test)
add_test(NAME desktop_ux COMMAND desktop_ux_test)

add_library(fake_jlink_shim SHARED fake_jlink_dll.c)
add_executable(jlink_flasher_test jlink_flasher_test.cpp
    "${APP}/firmwareimage.cpp" "${APP}/firmwareimage.h"
    "${APP}/jlinkdriver.cpp" "${APP}/jlinkdriver.h"
    "${APP}/jlinkflasherwidget.cpp" "${APP}/jlinkflasherwidget.h"
    "${APP}/fluent-icons.qrc")
add_dependencies(jlink_flasher_test fake_jlink_shim)
set_target_properties(jlink_flasher_test PROPERTIES AUTORCC ON)
target_include_directories(jlink_flasher_test PRIVATE "${APP}")
target_compile_definitions(jlink_flasher_test PRIVATE
    FAKE_JLINK_SHIM_PATH="$<TARGET_FILE:fake_jlink_shim>")
target_link_libraries(jlink_flasher_test PRIVATE Qt6::Widgets Qt6::Test)
add_test(NAME jlink_flasher COMMAND jlink_flasher_test)

include("${CMAKE_CURRENT_LIST_DIR}/../qt-offscreen.cmake")
widetemp_offscreen_tests(maintenance_ui combo_style desktop_ux jlink_flasher)
