#!/bin/sh
# Linux x86-64. Optional argument: path to the original v57 probe log.
set -eu
if [ "$#" -gt 0 ]; then
    case "$1" in /*) ;; *) set -- "$PWD/$1" ;; esac
fi
cd "$(dirname "$0")/../.."
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
cc=${CC:-cc}
compile_test() {
    "$cc" -std=gnu11 -O2 -ffunction-sections -fdata-sections -Igow3_pc -Igow3_pc/src \
        ${CFLAGS:-} "$@" -pthread -Wl,--gc-sections
}
compile_test xbox/tests/heap-trace.c gow3_pc/src/runtime.c -o "$build/heap"
compile_test xbox/tests/boot-runtime.c gow3_pc/src/runtime_memory.c \
    gow3_pc/src/runtime_thread.c -o "$build/boot"
# Also check the separate PC build of the shared thread-key implementation.
compile_test -c gow3_pc/src/runtime_kernel.c -o "$build/kernel.o"
"$build/heap"
timeout 30s "$build/boot" "$@"
node xbox/tests/probe-regression.cjs
if [ "$#" -gt 0 ]; then node xbox/tests/probe-regression.cjs "$1"; fi
