# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet

enable_language(CXX)
find_package(verilator REQUIRED HINTS $ENV{VERILATOR_ROOT})

# Use the Efinity source manifest, with packages before their consumers.
set(GW_MODEL_PROJECT "${GW_MODEL_DIR}/EconoPET.xml")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${GW_MODEL_PROJECT}")
file(STRINGS "${GW_MODEL_PROJECT}" GW_MODEL_ENTRIES
    REGEX "<efx:(design|sim)_file[^>]*name=\"[^\"]+\"")
set(GW_MODEL_PACKAGES)
set(GW_MODEL_SOURCES)
foreach(ENTRY IN LISTS GW_MODEL_ENTRIES)
    string(REGEX REPLACE ".*name=\"([^\"]+)\".*" "\\1" SOURCE_PATH "${ENTRY}")
    if(SOURCE_PATH MATCHES "_pkg\\.sv$")
        list(APPEND GW_MODEL_PACKAGES "${GW_MODEL_DIR}/${SOURCE_PATH}")
    elseif(NOT SOURCE_PATH MATCHES "\\.svh$" AND NOT SOURCE_PATH MATCHES "_tb\\.sv$")
        list(APPEND GW_MODEL_SOURCES "${GW_MODEL_DIR}/${SOURCE_PATH}")
    endif()
endforeach()
set(GW_MODEL_SOURCES ${GW_MODEL_PACKAGES} ${GW_MODEL_SOURCES})
list(REMOVE_DUPLICATES GW_MODEL_SOURCES)

# Build the shared Verilator runtime once instead of recompiling it per model.
# Every model calls verilate() with identical options, so runtime definitions
# and flags are copied from the first model.
add_library(verilator_runtime STATIC EXCLUDE_FROM_ALL)
target_compile_features(verilator_runtime PRIVATE cxx_std_20)
target_compile_options(verilator_runtime PRIVATE -Os)
target_include_directories(verilator_runtime PRIVATE
    "${VERILATOR_ROOT}/include" "${VERILATOR_ROOT}/include/vltstd")
set_target_properties(verilator_runtime PROPERTIES INTERPROCEDURAL_OPTIMIZATION FALSE)
set(GW_VERILATOR_RUNTIME_SOURCES "")
set(GW_VERILATOR_RUNTIME_CONFIGURED FALSE)

# Build generated-only models with compilation and linking scheduled by Ninja.
function(add_gateware_model NAME)
    set(MODEL_TARGET ${NAME}_vl_model)
    set(EXECUTABLE_TARGET ${NAME}_vl)
    set(MODEL_SOURCES ${GW_MODEL_SOURCES} "${GW_MODEL_DIR}/sim/${NAME}.sv")
    list(REMOVE_DUPLICATES MODEL_SOURCES)
    add_library(${MODEL_TARGET} OBJECT EXCLUDE_FROM_ALL)
    target_compile_features(${MODEL_TARGET} PRIVATE cxx_std_20)
    target_compile_options(${MODEL_TARGET} PRIVATE -march=native)
    set_target_properties(${MODEL_TARGET} PROPERTIES INTERPROCEDURAL_OPTIMIZATION FALSE)
    verilate(${MODEL_TARGET}
        PREFIX V${NAME}
        TOP_MODULE ${NAME}
        SOURCES ${MODEL_SOURCES} "${GW_MODEL_DIR}/verilator.vlt"
        # Match verilated.mk defaults; CMake RelWithDebInfo otherwise compiles slow files at -O2.
        OPT_FAST -Os
        OPT_SLOW -O0
        # Refresh the native dependency manifest on build-time regeneration too.
        VERILATOR_ARGS --make cmake --main --timing --assert
            --x-assign unique --x-initial unique
            --timescale 1ns/1ps -Wno-fatal -Wno-lint -Wno-style
            "-I${GW_MODEL_DIR}" "-I${GW_MODEL_DIR}/external/m6502/rtl"
            "-DECONOPET_ROMS_DIR=\"${ECONOPET_ROMS_DIR}\"")

    # Move shared Verilator runtime sources off each model target onto verilator_runtime.
    get_property(_MODEL_SRCS TARGET ${MODEL_TARGET} PROPERTY SOURCES)
    set(_RUNTIME_SRCS "")
    foreach(_SRC IN LISTS _MODEL_SRCS)
        string(FIND "${_SRC}" "${VERILATOR_ROOT}/include/" _POS)
        if(_POS EQUAL 0 AND _SRC MATCHES "\\.cpp$")
            list(APPEND _RUNTIME_SRCS "${_SRC}")
        endif()
    endforeach()
    if(_RUNTIME_SRCS)
        list(REMOVE_ITEM _MODEL_SRCS ${_RUNTIME_SRCS})
        set_target_properties(${MODEL_TARGET} PROPERTIES SOURCES "${_MODEL_SRCS}")
        list(GET _RUNTIME_SRCS 0 _FIRST_RT_SRC)
        get_source_file_property(_RT_FLAGS "${_FIRST_RT_SRC}" COMPILE_FLAGS)
        # Clear per-source flags so verilate() does not stack duplicates across models.
        set_source_files_properties(${_RUNTIME_SRCS} PROPERTIES COMPILE_FLAGS "")

        if(NOT GW_VERILATOR_RUNTIME_CONFIGURED)
            get_property(_MODEL_DEFS TARGET ${MODEL_TARGET} PROPERTY COMPILE_DEFINITIONS)
            get_property(_MODEL_OPTS TARGET ${MODEL_TARGET} PROPERTY COMPILE_OPTIONS)
            target_compile_definitions(verilator_runtime PRIVATE ${_MODEL_DEFS})
            target_compile_options(verilator_runtime PRIVATE ${_MODEL_OPTS})
            if(_RT_FLAGS AND NOT _RT_FLAGS STREQUAL "NOTFOUND")
                separate_arguments(_RT_FLAG_LIST UNIX_COMMAND "${_RT_FLAGS}")
                target_compile_options(verilator_runtime PRIVATE ${_RT_FLAG_LIST})
            endif()
            set(GW_VERILATOR_RUNTIME_CONFIGURED TRUE PARENT_SCOPE)
        endif()

        foreach(_RT_SRC IN LISTS _RUNTIME_SRCS)
            if(NOT _RT_SRC IN_LIST GW_VERILATOR_RUNTIME_SOURCES)
                target_sources(verilator_runtime PRIVATE "${_RT_SRC}")
                list(APPEND GW_VERILATOR_RUNTIME_SOURCES "${_RT_SRC}")
            endif()
        endforeach()
        set(GW_VERILATOR_RUNTIME_SOURCES "${GW_VERILATOR_RUNTIME_SOURCES}" PARENT_SCOPE)
    endif()

    add_executable(${EXECUTABLE_TARGET} EXCLUDE_FROM_ALL)
    target_link_libraries(${EXECUTABLE_TARGET} PRIVATE ${MODEL_TARGET} verilator_runtime)
    set_target_properties(${EXECUTABLE_TARGET} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
        INTERPROCEDURAL_OPTIMIZATION FALSE)
    add_dependencies(gateware_models ${EXECUTABLE_TARGET})
endfunction()
