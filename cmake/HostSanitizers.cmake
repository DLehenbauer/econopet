# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet

# Enable AddressSanitizer (with LeakSanitizer) and UndefinedBehaviorSanitizer
# for all targets defined in the current directory and its subdirectories after
# this call. Keep Verilated models and high-frequency simulation models outside
# this scope so simulation speed is unaffected.
set(ECONOPET_HOST_SANITIZER_COMPILE_OPTIONS
    -fsanitize=address,undefined
    -fno-sanitize-recover=all
    -fsanitize-address-use-after-scope
    -fno-omit-frame-pointer)

set(ECONOPET_HOST_SANITIZER_LINK_OPTIONS
    -fsanitize=address,undefined)

# Strict runtime defaults for sanitized host CTest targets.
# allocator_may_return_null=1 allows intentional allocation-failure tests (e.g.
# vetted_malloc(SIZE_MAX)) to observe NULL instead of aborting inside ASan.
set(ECONOPET_HOST_SANITIZER_ENV
    "ASAN_OPTIONS=strict_string_checks=1:check_initialization_order=1:detect_leaks=1:allocator_may_return_null=1;UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")

set(ECONOPET_HOST_SANITIZER_FATAL_ENV
    "ASAN_OPTIONS=strict_string_checks=1:check_initialization_order=1:detect_leaks=0:allocator_may_return_null=1;UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")

macro(econopet_enable_host_sanitizers)
    add_compile_options(${ECONOPET_HOST_SANITIZER_COMPILE_OPTIONS})
    add_link_options(${ECONOPET_HOST_SANITIZER_LINK_OPTIONS})
endmacro()
