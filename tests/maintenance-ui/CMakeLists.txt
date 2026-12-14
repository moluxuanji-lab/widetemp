cmake_minimum_required(VERSION 3.16)
project(WidetempMaintenanceUiTest LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Widgets Network Test)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets Network Test)
enable_testing()
set(APP "${CMAKE_CURRENT_SOURCE_DIR}/../../widetemp-desktop")
add_executable(maintenance_ui_test maintenance_ui_test.cpp
    "${APP}/modbusuptimewidget.cpp" "${APP}/modbusuptimewidget.h"
    "${APP}/devicerestartbutton.cpp" "${APP}/devicerestartbutton.h"
    "${APP}/detectorpanel.cpp" "${APP}/detectorpanel.h"
    "${APP}/detectortelemetry.cpp" "${APP}/detectortelemetry.h")
target_include_directories(maintenance_ui_test PRIVATE "${APP}")
target_link_libraries(maintenance_ui_test PRIVATE Qt${QT_VERSION_MAJOR}::Widgets Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::Test)
add_test(NAME maintenance_ui COMMAND maintenance_ui_test)
set_tests_properties(maintenance_ui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Link the restart UI dependency of ModbusUptimeWidget.
target_sources(maintenance_ui_test PRIVATE "${APP}/devicerestartbutton.cpp" "${APP}/devicerestartbutton.h")

add_executable(combo_style_test combo_style_test.cpp "${APP}/fluent-icons.qrc")
set_target_properties(combo_style_test PROPERTIES AUTORCC ON)
target_include_directories(combo_style_test PRIVATE "${APP}")
target_link_libraries(combo_style_test PRIVATE Qt${QT_VERSION_MAJOR}::Widgets Qt${QT_VERSION_MAJOR}::Test)
add_test(NAME combo_style COMMAND combo_style_test)
set_tests_properties(combo_style PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
