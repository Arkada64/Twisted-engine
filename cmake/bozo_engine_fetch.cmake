# Our BozoEngine tree (a fork of The Bozos' BozoEngine, MIT). This fork builds with our engine and never downloads
# The Bozos' engine release. The tree is found in this order:
#   - the BOZO_ENGINE_DIR environment variable;
#   - BozoEngine/ in this source folder, when it is a checkout of ours (.git) or our engine bundled in a release source
#     folder (no .release marker: that marker belongs to The Bozos' downloaded release);
#   - ../BozoEngine beside this repository (D:/TMB Merge/BozoEngine next to D:/TMB Merge/TMB_Recomp).
# Included by cmake/bozo.cmake and launcher/CMakeLists.txt when they are not given another tree (--engine, BOZO_ENGINE_DIR
# cache variable). cmake/bozo_engine.json keeps the upstream version our engine started from (0.7.122), for reference.
cmake_minimum_required(VERSION 3.20)
get_filename_component(bozo_engine_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(bozo_engine_tree "")
set(_bozo_engine_candidates "")
if(DEFINED ENV{BOZO_ENGINE_DIR} AND NOT "$ENV{BOZO_ENGINE_DIR}" STREQUAL "")
    list(APPEND _bozo_engine_candidates "$ENV{BOZO_ENGINE_DIR}")
endif()
if(EXISTS "${bozo_engine_root}/BozoEngine/CMakeLists.txt" AND
   (EXISTS "${bozo_engine_root}/BozoEngine/.git" OR NOT EXISTS "${bozo_engine_root}/BozoEngine/.release"))
    list(APPEND _bozo_engine_candidates "${bozo_engine_root}/BozoEngine")
endif()
if(EXISTS "${bozo_engine_root}/../BozoEngine/CMakeLists.txt")
    list(APPEND _bozo_engine_candidates "${bozo_engine_root}/../BozoEngine")
endif()
foreach(_bozo_engine_candidate IN LISTS _bozo_engine_candidates)
    if(bozo_engine_tree STREQUAL "" AND EXISTS "${_bozo_engine_candidate}/CMakeLists.txt")
        get_filename_component(bozo_engine_tree "${_bozo_engine_candidate}" ABSOLUTE)
    endif()
endforeach()
if(bozo_engine_tree STREQUAL "")
    message(FATAL_ERROR "BozoEngine: our BozoEngine tree was not found. Put our checkout at ../BozoEngine beside "
                        "this repository (D:/TMB Merge/BozoEngine), or pass BOZO_ENGINE_DIR / --engine <dir>.")
endif()
