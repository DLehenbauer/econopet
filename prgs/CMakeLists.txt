# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet

cmake_minimum_required(VERSION 3.13)
project(prgs LANGUAGES NONE)

add_subdirectory(test/bp)
add_subdirectory(test/colortest)
add_subdirectory(test/open-bus)
add_subdirectory(test/reload)
add_subdirectory(diag/drive-test)
add_subdirectory(diag/drive-golden)
