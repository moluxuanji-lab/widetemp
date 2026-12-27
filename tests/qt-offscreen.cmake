# SPDX-License-Identifier: GPL-3.0-or-later
function(widetemp_offscreen_tests)
    set(_qt_test_env "QT_QPA_PLATFORM=offscreen")
    set(WIDETEMP_OFFSCREEN_FONTDIR "$ENV{QT_QPA_FONTDIR}" CACHE PATH
        "Directory containing .ttf/.otf font(s) for Windows Qt offscreen tests")
    if(WIN32)
        # Windows runners can route QtTest output to the debugger instead of CTest.
        list(APPEND _qt_test_env "QT_FORCE_STDERR_LOGGING=1")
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
            list(APPEND _qt_test_env "QT_QPA_FONTDIR=${_override_dir}")
            message(STATUS "Qt offscreen font dir (override): ${_override_dir}")
        else()
            if(DEFINED ENV{SystemRoot} AND EXISTS "$ENV{SystemRoot}/Fonts")
                file(TO_CMAKE_PATH "$ENV{SystemRoot}/Fonts" WIN_SYSTEM_FONTS)
            else()
                set(WIN_SYSTEM_FONTS "C:/Windows/Fonts")
            endif()
            set(OFFSCREEN_FONT_DIR "${CMAKE_CURRENT_BINARY_DIR}/offscreen-fonts")
            file(GLOB _stale_fonts "${OFFSCREEN_FONT_DIR}/*.ttf" "${OFFSCREEN_FONT_DIR}/*.otf")
            if(_stale_fonts)
                file(REMOVE ${_stale_fonts})
            endif()
            file(MAKE_DIRECTORY "${OFFSCREEN_FONT_DIR}")
            set(_selected_font "")
            foreach(font_name IN ITEMS "NotoSansSC-VF.ttf" "malgun.ttf")
                if(EXISTS "${WIN_SYSTEM_FONTS}/${font_name}")
                    configure_file(
                        "${WIN_SYSTEM_FONTS}/${font_name}"
                        "${OFFSCREEN_FONT_DIR}/${font_name}"
                        COPYONLY)
                    set(_selected_font "${WIN_SYSTEM_FONTS}/${font_name}")
                    list(APPEND _qt_test_env "QT_QPA_FONTDIR=${OFFSCREEN_FONT_DIR}")
                    message(STATUS "Qt offscreen font: ${_selected_font}")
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
    set_tests_properties(${ARGN} PROPERTIES ENVIRONMENT "${_qt_test_env}")
endfunction()
