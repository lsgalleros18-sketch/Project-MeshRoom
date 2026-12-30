cmake_minimum_required(VERSION 3.16.0)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(MeshRoom)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/src/build_builtin_admin.py"
            "${CMAKE_SOURCE_DIR}/admin_password.txt" "${CMAKE_SOURCE_DIR}/src/builtin_admin.h"
    RESULT_VARIABLE builtin_admin_result)
if(NOT builtin_admin_result EQUAL 0)
    message(FATAL_ERROR "Built-in admin credential generation failed")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/admin_password.txt"
    "${CMAKE_SOURCE_DIR}/src/build_builtin_admin.py")
