cmake_minimum_required(VERSION 3.20)
project(ApkInfo LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(apkcore STATIC ApkCore.cpp ApkCore.h)

add_executable(ApkInfo WIN32 ApkInfo.cpp ApkInfo.rc resource.h app.manifest)
set_target_properties(ApkInfo PROPERTIES
    OUTPUT_NAME "ApkInfo"
    LINK_FLAGS "/SUBSYSTEM:WINDOWS")
target_link_libraries(ApkInfo PRIVATE apkcore comctl32 shell32 ole32 windowscodecs msimg32 bcrypt crypt32)

add_library(ApkThumb SHARED ApkThumb.cpp ApkThumb.def ApkCore.cpp ApkCore.h)
target_link_libraries(ApkThumb PRIVATE ole32 shell32 windowscodecs)

if(MSVC)
    add_compile_options(/W3 /utf-8)
    add_compile_definitions(NOMINMAX)
endif()
