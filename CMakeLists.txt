cmake_minimum_required(VERSION 3.20)

project(GameValueHelper VERSION 0.1 LANGUAGES CXX)

if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()

add_executable(GameValueHelper WIN32 main.cpp)

target_compile_features(GameValueHelper PRIVATE cxx_std_17)
target_compile_definitions(
    GameValueHelper
    PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)

if(MSVC)
    # /MT: static multi-threaded CRT. No MSVCP*.dll or VCRUNTIME*.dll.
    set_property(
        TARGET GameValueHelper
        PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")

    target_compile_options(
        GameValueHelper
        PRIVATE
            /utf-8
            /W4
            /permissive-
            $<$<CONFIG:Release>:/O2>
            $<$<CONFIG:Release>:/Ob2>
            $<$<CONFIG:Release>:/GL>
            $<$<CONFIG:Release>:/Gy>
            $<$<CONFIG:Release>:/Gw>
            $<$<CONFIG:Release>:/GF>
            $<$<CONFIG:Release>:/DNDEBUG>)

    target_link_options(
        GameValueHelper
        PRIVATE
            $<$<CONFIG:Release>:/INCREMENTAL:NO>
            $<$<CONFIG:Release>:/OPT:REF>
            $<$<CONFIG:Release>:/OPT:ICF>
            $<$<CONFIG:Release>:/LTCG>)
else()
    target_compile_options(
        GameValueHelper
        PRIVATE
            -municode
            -Wall
            -Wextra
            $<$<CONFIG:Release>:-O3>
            $<$<CONFIG:Release>:-ffunction-sections>
            $<$<CONFIG:Release>:-fdata-sections>)

    target_link_options(
        GameValueHelper
        PRIVATE
            -municode
            $<$<CONFIG:Release>:-static>
            $<$<CONFIG:Release>:-static-libgcc>
            $<$<CONFIG:Release>:-static-libstdc++>
            $<$<CONFIG:Release>:-s>
            $<$<CONFIG:Release>:-Wl,--gc-sections>)
endif()

target_link_libraries(
    GameValueHelper
    PRIVATE comctl32 psapi shell32 user32 gdi32)
