cmake_minimum_required(VERSION 3.16)
project(WidetempTftpDownloadTest LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
enable_testing()

find_package(Qt6 REQUIRED COMPONENTS Core Network Test)
set(WORKER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../widetemp-desktop")
add_executable(tftp_download_test download_test.cpp
    "${WORKER_DIR}/tftpclientworker.cpp" "${WORKER_DIR}/tftpclientworker.h")
target_include_directories(tftp_download_test PRIVATE "${WORKER_DIR}")
target_link_libraries(tftp_download_test PRIVATE Qt6::Core
    Qt6::Network Qt6::Test)
add_test(NAME tftp_download_test COMMAND tftp_download_test -o "${CMAKE_CURRENT_BINARY_DIR}/tftp_download_test.log,txt")

set(CMAKE_AUTOUIC ON)
find_package(Qt6 REQUIRED COMPONENTS Widgets)
add_executable(tftp_widget_test widget_test.cpp
    "${WORKER_DIR}/tftpclientwidget.cpp" "${WORKER_DIR}/tftpclientwidget.h"
    "${WORKER_DIR}/tftpclientwidget.ui"
    "${WORKER_DIR}/stylehelper.cpp"
    "${WORKER_DIR}/tftpclientworker.cpp" "${WORKER_DIR}/tftpclientworker.h")
target_include_directories(tftp_widget_test PRIVATE "${WORKER_DIR}")
target_link_libraries(tftp_widget_test PRIVATE Qt6::Widgets
    Qt6::Network Qt6::Test)
add_test(NAME tftp_widget_test COMMAND tftp_widget_test -o "${CMAKE_CURRENT_BINARY_DIR}/tftp_widget_test.log,txt")
set_tests_properties(tftp_widget_test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

find_package(CURL 8.14 REQUIRED)
target_link_libraries(tftp_download_test PRIVATE CURL::libcurl)
target_link_libraries(tftp_widget_test PRIVATE CURL::libcurl)
