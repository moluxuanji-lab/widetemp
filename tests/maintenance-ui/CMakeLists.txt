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

add_executable(combo_style_test combo_style_test.cpp "${APP}/fluent-icons.qrc")
set_target_properties(combo_style_test PROPERTIES AUTORCC ON)
target_include_directories(combo_style_test PRIVATE "${APP}")
target_link_libraries(combo_style_test PRIVATE Qt${QT_VERSION_MAJOR}::Widgets Qt${QT_VERSION_MAJOR}::Test)
add_test(NAME combo_style COMMAND combo_style_test)

set(MAINTENANCE_UI_TEST_ENV "QT_QPA_PLATFORM=offscreen")
if(WIN32)
    # Windows runners can route QtTest output to the debugger instead of CTest.
    list(APPEND MAINTENANCE_UI_TEST_ENV "QT_FORCE_STDERR_LOGGING=1")
    # Qt 6 offscreen on Windows has no font directory of its own and ignores
    # .ttc collections. Expose one CJK .ttf so the Chinese labels measure and
    # render the same way on every machine; honour an explicit override.
    if(NOT DEFINED ENV{QT_QPA_FONTDIR} OR "$ENV{QT_QPA_FONTDIR}" STREQUAL "")
        if(DEFINED ENV{SystemRoot} AND EXISTS "$ENV{SystemRoot}/Fonts")
            file(TO_CMAKE_PATH "$ENV{SystemRoot}/Fonts" WIN_SYSTEM_FONTS)
        else()
            set(WIN_SYSTEM_FONTS "C:/Windows/Fonts")
        endif()
        set(OFFSCREEN_FONT_DIR "${CMAKE_CURRENT_BINARY_DIR}/offscreen-fonts")
        file(MAKE_DIRECTORY "${OFFSCREEN_FONT_DIR}")
        foreach(font_name IN ITEMS "NotoSansSC-VF.ttf" "malgun.ttf")
            if(EXISTS "${WIN_SYSTEM_FONTS}/${font_name}")
                configure_file(
                    "${WIN_SYSTEM_FONTS}/${font_name}"
                    "${OFFSCREEN_FONT_DIR}/${font_name}"
                    COPYONLY)
                list(APPEND MAINTENANCE_UI_TEST_ENV "QT_QPA_FONTDIR=${OFFSCREEN_FONT_DIR}")
                break()
            endif()
        endforeach()
    endif()
endif()
set_tests_properties(maintenance_ui combo_style PROPERTIES ENVIRONMENT "${MAINTENANCE_UI_TEST_ENV}")
