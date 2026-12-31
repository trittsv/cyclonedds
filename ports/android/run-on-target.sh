#!/bin/bash
#
# Runs a command in the Android emulator, for use as CMAKE_CROSSCOMPILING_EMULATOR.
# The files must have the same path in the emulator as on the host.
#
set -e

command="cd $(printf '%q' "$PWD") &&"
# Set for the tests by CTest
if [[ -n "$LD_LIBRARY_PATH" ]]; then
  command+=" export LD_LIBRARY_PATH=$(printf '%q' "$LD_LIBRARY_PATH") &&"
fi
if [[ -n "$CYCLONEDDS_URI" ]]; then
  command+=" export CYCLONEDDS_URI=$(printf '%q' "$CYCLONEDDS_URI") &&"
fi
command+=" exec$(printf ' %q' "$@")"

exec adb shell -n -T "$command"
