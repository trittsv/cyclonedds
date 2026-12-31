#!/bin/bash
#
# Copies the source and build directory to the running Android emulator and runs the
# tests there. The build must be in "build" in the given source directory, with
# run-on-target.sh as CMAKE_CROSSCOMPILING_EMULATOR. Other arguments are passed to ctest.
#
set -e

source_dir="$1"
shift

# Some of the tests use files from the source directory
tar -c -f - -C / --exclude='*.o' --exclude='*.a' --exclude=CMakeFiles "${source_dir#/}/src" "${source_dir#/}/build" |
  adb shell -T 'cd / && tar -x -f -'

cd "$source_dir/build"
ctest --repeat after-timeout:3 -j 4 --output-on-failure -T test "$@"
