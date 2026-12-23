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

add_executable(desktop_ux_test desktop_ux_test.cpp
    "${APP}/etherconfigwidget.cpp" "${APP}/etherconfigwidget.h" "${APP}/etherconfigwidget.ui"
    "${APP}/cansenderwidget.cpp" "${APP}/cansenderwidget.h" "${APP}/cansenderwidget.ui"
    "${APP}/cansender.cpp" "${APP}/cansender.h"
    "${APP}/networkmanager.cpp" "${APP}/networkmanager.h"
    "${APP}/configmanager.cpp" "${APP}/configmanager.h"
    "${APP}/stylehelper.cpp" "${APP}/stylehelper.h"
    "${APP}/fluent-icons.qrc")
set_target_properties(desktop_ux_test PROPERTIES AUTOUIC ON AUTORCC ON)
target_include_directories(desktop_ux_test PRIVATE "${APP}")
target_link_libraries(desktop_ux_test PRIVATE
    Qt${QT_VERSION_MAJOR}::Widgets Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::Test)
add_test(NAME desktop_ux COMMAND desktop_ux_test)

set(MAINTENANCE_UI_TEST_ENV "QT_QPA_PLATFORM=offscreen")
set(WIDETEMP_OFFSCREEN_FONTDIR "$ENV{QT_QPA_FONTDIR}" CACHE PATH
    "Directory containing .ttf/.otf font(s) for Windows Qt offscreen tests")
if(WIN32)
    # Windows runners can route QtTest output to the debugger instead of CTest.
    list(APPEND MAINTENANCE_UI_TEST_ENV "QT_FORCE_STDERR_LOGGING=1")
    # Qt 6 offscreen on Windows uses QFreeTypeFontDatabase, has no default font
    # directory, and ignores .ttc collections. Prefer NotoSansSC-VF.ttf for full
    # Simplified Chinese coverage; fall back to Windows' built-in malgun.ttf
    # (a Korean font missing some SC glyphs) only so Windows Server runners can
    # execute the tests without bundling a multi-megabyte font in Git.
    # This does not guarantee identical glyph metrics across machines.
    if(NOT "${WIDETEMP_OFFSCREEN_FONTDIR}" STREQUAL "")
        file(TO_CMAKE_PATH "${WIDETEMP_OFFSCREEN_FONTDIR}" _override_dir)
        if(NOT IS_DIRECTORY "${_override_dir}")
            message(FATAL_ERROR "WIDETEMP_OFFSCREEN_FONTDIR is not a directory: ${_override_dir}")
        endif()
        file(GLOB _override_fonts
            "${_override_dir}/*.ttf" "${_override_dir}/*.TTF"
            "${_override_dir}/*.otf" "${_override_dir}/*.OTF")
        if(NOT _override_fonts)
            message(FATAL_ERROR "WIDETEMP_OFFSCREEN_FONTDIR contains no .ttf or .otf fonts: ${_override_dir}")
        endif()
        # Write the override into CTest's ENVIRONMENT so a clean shell still sees it.
        list(APPEND MAINTENANCE_UI_TEST_ENV "QT_QPA_FONTDIR=${_override_dir}")
        message(STATUS "maintenance-ui offscreen font dir (override): ${_override_dir}")
    else()
        if(DEFINED ENV{SystemRoot} AND EXISTS "$ENV{SystemRoot}/Fonts")
            file(TO_CMAKE_PATH "$ENV{SystemRoot}/Fonts" WIN_SYSTEM_FONTS)
        else()
            set(WIN_SYSTEM_FONTS "C:/Windows/Fonts")
        endif()
        set(OFFSCREEN_FONT_DIR "${CMAKE_CURRENT_BINARY_DIR}/offscreen-fonts")
        file(REMOVE_RECURSE "${OFFSCREEN_FONT_DIR}")
        file(MAKE_DIRECTORY "${OFFSCREEN_FONT_DIR}")
        set(_selected_font "")
        foreach(font_name IN ITEMS "NotoSansSC-VF.ttf" "malgun.ttf")
            if(EXISTS "${WIN_SYSTEM_FONTS}/${font_name}")
                configure_file(
                    "${WIN_SYSTEM_FONTS}/${font_name}"
                    "${OFFSCREEN_FONT_DIR}/${font_name}"
                    COPYONLY)
                set(_selected_font "${WIN_SYSTEM_FONTS}/${font_name}")
                list(APPEND MAINTENANCE_UI_TEST_ENV "QT_QPA_FONTDIR=${OFFSCREEN_FONT_DIR}")
                message(STATUS "maintenance-ui offscreen font: ${_selected_font}")
                break()
            endif()
        endforeach()
        if("${_selected_font}" STREQUAL "")
            message(FATAL_ERROR
                "No candidate .ttf font (NotoSansSC-VF.ttf, malgun.ttf) found in ${WIN_SYSTEM_FONTS}; "
                "set WIDETEMP_OFFSCREEN_FONTDIR or QT_QPA_FONTDIR.")
        endif()
    endif()
endif()
set_tests_properties(maintenance_ui combo_style desktop_ux PROPERTIES ENVIRONMENT "${MAINTENANCE_UI_TEST_ENV}")
