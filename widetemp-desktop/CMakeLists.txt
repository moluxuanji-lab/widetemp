cmake_minimum_required(VERSION 3.16)

project(Widetemp VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Widgets Network Sql)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets Network Sql)

include_directories(
${PROJECT_SOURCE_DIR}
${PROJECT_SOURCE_DIR}/Header\ Files
)

set(RESTART_UI_SOURCES devicerestartbutton.h devicerestartbutton.cpp)
set(MODBUS_QT_SOURCES
        modbusuptimewidget.h modbusuptimewidget.cpp
        detectortelemetry.h detectortelemetry.cpp
        detectorpanel.h detectorpanel.cpp detectorcardview.h
)

set(PROJECT_SOURCES
        ${RESTART_UI_SOURCES}
        main.cpp
        mainwindow.cpp
        mainwindow.h
        mainwindow.ui
        fluent-icons.qrc
        deviceconfigdraft.h deviceconfigdraft.cpp
        deviceconfigdraftwidget.h deviceconfigdraftwidget.cpp
        ${MODBUS_QT_SOURCES}
        historydata.cpp
        historydata.h
        historywidget.cpp
        historywidget.h
)

if(${QT_VERSION_MAJOR} GREATER_EQUAL 6)
    qt_add_executable(Widetemp
        MANUAL_FINALIZATION
        ${PROJECT_SOURCES}
        maincontroller.h maincontroller.cpp
        networkmanager.h networkmanager.cpp
        configmanager.h configmanager.cpp
        devicemodel.h
        stylehelper.h stylehelper.cpp
        canparser.h canparser.cpp
        canreceiver.h canreceiver.cpp
        cansender.h cansender.cpp
        cansenderwidget.h cansenderwidget.cpp cansenderwidget.ui
        canreceiverwidget.h canreceiverwidget.cpp canreceiverwidget.ui
        tftpclientworker.h tftpclientworker.cpp
        tftpclientwidget.h tftpclientwidget.cpp tftpclientwidget.ui
        etherconfigwidget.h etherconfigwidget.cpp etherconfigwidget.ui
    )
# Define target properties for Android with Qt 6 as:
#    set_property(TARGET Widetemp APPEND PROPERTY QT_ANDROID_PACKAGE_SOURCE_DIR
#                 ${CMAKE_CURRENT_SOURCE_DIR}/android)
# For more information, see https://doc.qt.io/qt-6/qt-add-executable.html#target-creation
else()
    if(ANDROID)
        add_library(Widetemp SHARED
            ${PROJECT_SOURCES}
        )
# Define properties for Android with Qt 5 after find_package() calls as:
#    set(ANDROID_PACKAGE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/android")
    else()
        add_executable(Widetemp
            ${PROJECT_SOURCES}
        )
    endif()
endif()

target_compile_definitions(Widetemp PRIVATE WIDETEMP_DESKTOP_VERSION="${PROJECT_VERSION}")

target_link_libraries(Widetemp PRIVATE Qt${QT_VERSION_MAJOR}::Widgets Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::Sql)

find_package(CURL 8.14 REQUIRED)
target_link_libraries(Widetemp PRIVATE CURL::libcurl)
if(WIN32)
    target_link_libraries(Widetemp PRIVATE dwmapi)
endif()

# Qt for iOS sets MACOSX_BUNDLE_GUI_IDENTIFIER automatically since Qt 6.1.
# If you are developing for iOS or macOS you should consider setting an
# explicit, fixed bundle identifier manually though.
if(${QT_VERSION} VERSION_LESS 6.1.0)
  set(BUNDLE_ID_OPTION MACOSX_BUNDLE_GUI_IDENTIFIER com.example.20260201_czxmhxt)
endif()
set_target_properties(Widetemp PROPERTIES
    ${BUNDLE_ID_OPTION}
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION}
    MACOSX_BUNDLE TRUE
    WIN32_EXECUTABLE TRUE
)

include(GNUInstallDirs)
install(TARGETS Widetemp
    BUNDLE DESTINATION .
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

if(QT_VERSION_MAJOR EQUAL 6)
    qt_finalize_executable(Widetemp)
endif()

option(WIDETEMP_BUILD_MODBUS_TESTS "Build loopback Modbus monitoring tests" OFF)
if(WIDETEMP_BUILD_MODBUS_TESTS)
    enable_language(C)
    enable_testing()
    find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Test)
    add_executable(widetemp_network_settings_test
        "../tests/network_settings/settings_test.cpp" configmanager.cpp)
    target_link_libraries(widetemp_network_settings_test PRIVATE
        Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME widetemp_network_settings COMMAND widetemp_network_settings_test)
    add_executable(widetemp_can_monitor_test
        "../tests/can/monitor_test.cpp"
        canreceiverwidget.cpp canreceiverwidget.ui stylehelper.cpp
        maincontroller.cpp networkmanager.cpp configmanager.cpp
        canreceiver.cpp canparser.cpp cansender.cpp)
    target_link_libraries(widetemp_can_monitor_test PRIVATE
        Qt${QT_VERSION_MAJOR}::Widgets Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME widetemp_can_monitor COMMAND widetemp_can_monitor_test)
    set_tests_properties(widetemp_can_monitor PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_FORCE_STDERR_LOGGING=1")
    set(MODBUS_FW_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../lince_FireExitingGuisherController/applications")
    set(MODBUS_TEST_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../tests/modbus")
    set(MODBUS_PROTOCOL_SOURCES
        "${MODBUS_FW_DIR}/modbus_uptime_protocol.c"
        "${MODBUS_FW_DIR}/modbus_detector_telemetry.c")
    add_executable(modbus_uptime_protocol_test
        "${MODBUS_TEST_DIR}/protocol_test.c" ${MODBUS_PROTOCOL_SOURCES})
    target_include_directories(modbus_uptime_protocol_test PRIVATE "${MODBUS_FW_DIR}")
    add_test(NAME modbus_uptime_protocol COMMAND modbus_uptime_protocol_test)
    add_executable(modbus_uptime_widget_test
        "${MODBUS_TEST_DIR}/widget_test.cpp" ${MODBUS_PROTOCOL_SOURCES}
        "${MODBUS_FW_DIR}/config_store.c" deviceconfigdraftwidget.cpp deviceconfigdraft.cpp
        ${MODBUS_QT_SOURCES} ${RESTART_UI_SOURCES})
    target_include_directories(modbus_uptime_widget_test PRIVATE "${MODBUS_FW_DIR}")
    target_link_libraries(modbus_uptime_widget_test PRIVATE
        Qt${QT_VERSION_MAJOR}::Widgets Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::Test)
    target_compile_definitions(modbus_uptime_widget_test PRIVATE WIDETEMP_DESKTOP_VERSION="${PROJECT_VERSION}")
    add_test(NAME modbus_uptime_widget COMMAND modbus_uptime_widget_test)
    # Windows runners can route QtTest output to the debugger instead of CTest.
    set_tests_properties(modbus_uptime_widget PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_FORCE_STDERR_LOGGING=1")
    add_executable(modbus_config_widget_test
        "${MODBUS_TEST_DIR}/config_widget_test.cpp" "${MODBUS_FW_DIR}/modbus_uptime_protocol.c" "${MODBUS_FW_DIR}/config_store.c"
        deviceconfigdraftwidget.cpp deviceconfigdraft.cpp)
    target_include_directories(modbus_config_widget_test PRIVATE "${MODBUS_FW_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(modbus_config_widget_test PRIVATE Qt${QT_VERSION_MAJOR}::Widgets
        Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME modbus_config_widget COMMAND modbus_config_widget_test)
    set_tests_properties(modbus_config_widget PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

option(WIDETEMP_BUILD_RESTART_TESTS "Build Qt restart UI tests (no hardware or transport)" OFF)
if(WIDETEMP_BUILD_RESTART_TESTS)
    enable_testing()
    find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Test)
    add_executable(widetemp_restart_button_test
        "${CMAKE_CURRENT_SOURCE_DIR}/../tests/restart/widget_test.cpp"
        ${RESTART_UI_SOURCES} ${MODBUS_QT_SOURCES})
    target_link_libraries(widetemp_restart_button_test PRIVATE
        Qt${QT_VERSION_MAJOR}::Widgets Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::Test)
    enable_language(C)
    add_executable(widetemp_restart_protocol_test "../tests/restart/protocol_test.c")
    target_include_directories(widetemp_restart_protocol_test PRIVATE "../lince_FireExitingGuisherController/applications")
    add_test(NAME widetemp_restart_protocol COMMAND widetemp_restart_protocol_test)
    add_test(NAME widetemp_restart_button COMMAND widetemp_restart_button_test)
    set_tests_properties(widetemp_restart_button PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
