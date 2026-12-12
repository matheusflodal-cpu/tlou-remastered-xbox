#!/bin/sh
# Linux x86-64. Optional arguments: original v57 log, then a local
# boot-linked.bin and optionally red-zone.bin. The guest is never executed.
set -eu
if [ "$#" -gt 3 ]; then echo "usage: $0 [probe.log [boot-linked.bin [red-zone.bin]]]" >&2; exit 2; fi
absolute_input() {
    case "$1" in /*) printf '%s\n' "$1" ;; *) printf '%s/%s\n' "$PWD" "$1" ;; esac
}
image=
zone=
if [ "$#" -eq 3 ]; then zone=$(absolute_input "$3"); fi
if [ "$#" -ge 2 ]; then image=$(absolute_input "$2"); fi
if [ "$#" -gt 0 ]; then set -- "$(absolute_input "$1")"; fi
cd "$(dirname "$0")/../.."
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
cc=${CC:-cc}
compile_test() {
    "$cc" -std=gnu11 -O2 -ffunction-sections -fdata-sections -Igow3_pc -Igow3_pc/src \
        ${CFLAGS:-} "$@" -pthread -Wl,--gc-sections
}
compile_test xbox/tests/initializer-tables.c -o "$build/initializer-tables"
"$build/initializer-tables"
compile_test xbox/tests/heap-trace.c gow3_pc/src/runtime.c -o "$build/heap"
# Also check the separate PC build of the shared thread-key implementation.
compile_test -c gow3_pc/src/runtime_kernel.c -o "$build/kernel.o"
# The desktop service table includes the same heap trace implementation.
compile_test -c gow3_pc/src/runtime_services.c -o "$build/services.o"
compile_test xbox/tests/pc-memory.c -Wl,--wrap=realloc -o "$build/pc-memory"
timeout 10s "$build/pc-memory"
compile_test xbox/tests/pc-utimes.c -o "$build/pc-utimes"
timeout 10s "$build/pc-utimes"
# zlib is a Linux test dependency only, for generating valid PNG streams.
compile_test xbox/tests/pc-png.c -lz -o "$build/pc-png"
timeout 10s "$build/pc-png"
compile_test xbox/tests/pc-inet.c gow3_pc/src/runtime_thread.c -o "$build/pc-inet"
timeout 10s "$build/pc-inet"
compile_test xbox/tests/pc-rtc.c gow3_pc/src/runtime_rtc.c gow3_pc/src/runtime.c -o "$build/pc-rtc"
timeout 10s "$build/pc-rtc"
"$build/heap"
# Exercise both PC wall-time paths before the packaged resolver.
compile_test xbox/tests/pc-timezone.c gow3_pc/src/runtime_time.c \
    gow3_pc/src/runtime_thread.c -o "$build/pc-timezone"
timeout 10s "$build/pc-timezone"
compile_test xbox/tests/pc-module.c gow3_pc/src/runtime_thread.c -o "$build/pc-module"
timeout 10s "$build/pc-module"
# Build the same C++17 relocation loop as the packaged image loader.
cxx=${CXX:-c++}
compile_test -c gow3_pc/src/red_zone.c -o "$build/red-zone.o"
compile_test -c gow3_pc/src/cpu_check.c -o "$build/cpu.o"
"$cxx" -std=c++17 -O2 ${CXXFLAGS:-} xbox/tests/image-coverage.cpp \
    "$build/red-zone.o" "$build/cpu.o" -o "$build/image-coverage"
"$build/image-coverage"
"$cxx" -std=c++17 -O2 ${CXXFLAGS:-} -c xbox/tests/image-relocations.cpp -o "$build/reloc.o"
# Run both synchronization backends against the same Linux ABI tests.
for backend in desktop monitor; do
    echo "Testing $backend synchronization"
    define=
    if [ "$backend" = monitor ]; then define=-DTLOU_TEST_MONITOR; fi
    compile_test $define xbox/tests/boot-runtime.c xbox/platform/guest_clock.c \
        xbox/platform/app0.c gow3_pc/src/runtime_file.c \
        gow3_pc/src/runtime_memory.c \
        gow3_pc/src/runtime_thread.c gow3_pc/src/runtime_mutex.c \
        gow3_pc/src/runtime_rwlock.c gow3_pc/src/runtime_sema.c \
        "$build/reloc.o" "$build/red-zone.o" -lz -lstdc++ -o "$build/boot"
    if [ "$backend" = monitor ]; then
        timeout 30s "$build/boot" "$@"
    else
        timeout 30s "$build/boot"
    fi
done
node xbox/tests/verify-nids.cjs "$@"
node xbox/tests/probe-regression.cjs
if [ "$#" -gt 0 ]; then
    node xbox/tests/probe-regression.cjs "$1"
    node xbox/tests/audit-fixture.cjs "$build/boot" "$1"
    if [ -n "$image" ]; then
        set -- "$1" "$image"
        if [ -n "$zone" ]; then set -- "$@" "$zone"; fi
        timeout 60s "$build/boot" --audit-v57 "$@"
    fi
fi
