#!/bin/bash
#
# Runs a command on the target started by start-qemu.sh, for use as
# CMAKE_CROSSCOMPILING_EMULATOR. The files must have the same path on the target
# as on the host. QNX_SSH_CONFIG is the ssh_config written by start-qemu.sh.
#
set -e

command="cd $(printf '%q' "$PWD") &&"
# Set for the tests by CTest
if [[ -n "$LD_LIBRARY_PATH" ]]; then
  command+=" LD_LIBRARY_PATH=$(printf '%q' "$LD_LIBRARY_PATH")\${LD_LIBRARY_PATH:+:\$LD_LIBRARY_PATH}"
  command+=" && export LD_LIBRARY_PATH &&"
fi
if [[ -n "$CYCLONEDDS_URI" ]]; then
  command+=" CYCLONEDDS_URI=$(printf '%q' "$CYCLONEDDS_URI") && export CYCLONEDDS_URI &&"
fi
command+=" exec$(printf ' %q' "$@")"

exec ssh -n -F "${QNX_SSH_CONFIG:?}" qnx "$command"
