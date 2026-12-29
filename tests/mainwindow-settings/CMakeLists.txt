cmake_minimum_required(VERSION 3.16)
project(WidetempMainWindowSettingsTest LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)
find_package(Qt6 REQUIRED COMPONENTS Widgets Network SerialPort Test)
find_package(CURL 8.14 REQUIRED)
enable_testing()
set(APP "${CMAKE_CURRENT_SOURCE_DIR}/../../widetemp-desktop")
add_executable(mainwindow_settings_test mainwindow_settings_test.cpp
    "${APP}/mainwindow.cpp" "${APP}/mainwindow.h" "${APP}/mainwindow.ui"
    "${APP}/maincontroller.cpp" "${APP}/maincontroller.h"
    "${APP}/canbus.cpp" "${APP}/canbus.h"
    "${APP}/configmanager.cpp" "${APP}/configmanager.h"
    "${APP}/stylehelper.cpp" "${APP}/stylehelper.h"
    "${APP}/canparser.cpp" "${APP}/canparser.h"
    "${APP}/canreceiver.cpp" "${APP}/canreceiver.h"
    "${APP}/cansender.cpp" "${APP}/cansender.h"
    "${APP}/cansenderwidget.cpp" "${APP}/cansenderwidget.h" "${APP}/cansenderwidget.ui"
    "${APP}/canreceiverwidget.cpp" "${APP}/canreceiverwidget.h" "${APP}/canreceiverwidget.ui"
    "${APP}/tftpclientworker.cpp" "${APP}/tftpclientworker.h"
    "${APP}/tftpclientwidget.cpp" "${APP}/tftpclientwidget.h" "${APP}/tftpclientwidget.ui"
    "${APP}/firmwareimage.cpp" "${APP}/firmwareimage.h"
    "${APP}/jlinkdriver.cpp" "${APP}/jlinkdriver.h"
    "${APP}/jlinkflasherwidget.cpp" "${APP}/jlinkflasherwidget.h"
    "${APP}/terminalwidget.cpp" "${APP}/terminalconsole.cpp" "${APP}/telnetcodec.cpp"
    "${APP}/deviceconfigdraft.cpp" "${APP}/deviceconfigdraft.h"
    "${APP}/deviceconfigdraftwidget.cpp" "${APP}/deviceconfigdraftwidget.h"
    "${APP}/modbusuptimewidget.cpp" "${APP}/modbusuptimewidget.h"
    "${APP}/modbusmaintenanceclient.cpp" "${APP}/modbusmaintenanceclient.h"
    "${APP}/detectortelemetry.cpp" "${APP}/detectortelemetry.h"
    "${APP}/detectorpanel.cpp" "${APP}/detectorpanel.h"
    "${APP}/devicerestartbutton.cpp" "${APP}/devicerestartbutton.h"
    "${APP}/devicefactoryrestorebutton.cpp" "${APP}/devicefactoryrestorebutton.h"
    "${APP}/fluent-icons.qrc")
target_include_directories(mainwindow_settings_test PRIVATE "${APP}")
target_link_libraries(mainwindow_settings_test PRIVATE
    Qt6::Widgets Qt6::Network Qt6::SerialPort Qt6::Test CURL::libcurl)
if(WIN32)
    target_link_libraries(mainwindow_settings_test PRIVATE dwmapi)
endif()
add_test(NAME mainwindow_settings COMMAND mainwindow_settings_test)
include("${CMAKE_CURRENT_LIST_DIR}/../qt-offscreen.cmake")
widetemp_offscreen_tests(mainwindow_settings)
