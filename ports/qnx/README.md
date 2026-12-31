# QNX

Toolchain files for building Cyclone DDS with the QNX SDP 7.1 and 8.0, and the
files for running the tests with QNX 8.0 in QEMU. This is based on [Setting Up QNX
Build Pipelines in Open-source Repositories][1].

[1]: https://qnx.software/en/blog/2026/setting-up-qnx-build-pipelines-in-open-source-repositories

## Building

Cross-compiling requires a build of the IDL compiler for the host:

```
cmake -S . -B host -DCMAKE_INSTALL_PREFIX=$PWD/host/install
cmake --build host --target install

source ~/qnx800/qnxsdp-env.sh
cmake -S . -B build \
  -DCMAKE_TOOLCHAIN_FILE=$PWD/ports/qnx/qnx-sdp800-x86_64.cmake \
  -DCMAKE_PREFIX_PATH=$PWD/host/install
cmake --build build
```

## CI

The QNX SDP needs a (free, non-commercial) license and can't be redistributed, so
the `QNX` jobs use a private container image. They are skipped if there is no image
and for pull requests from forks, as these have no access to it. To set it up:

1. Get a [QNX Everywhere](https://qnx.software/en/developers/get-started/qnx-everywhere)
   license.
2. Add the repository secrets `QNX_USER` and `QNX_PASSWORD` (the myQNX account) and
   `QNX_LICENSE_KEY`.
3. Add the repository variable `QNX_IMAGE` with the name for the image, e.g.
   `ghcr.io/<owner>/cyclonedds-qnx:8.0`.
4. Run the workflow `QNX image`, which builds the image from the `Dockerfile` and
   pushes it. It also runs when the `Dockerfile` changes.
5. The first run can fail because the new package is public. It then only contains an
   empty image: change the visibility to private in the settings of the package and run
   the workflow again.

The image contains the SDP and the license, so the package must remain private.

The tests run with CTest on the host. `run-on-target.sh` is the
`CMAKE_CROSSCOMPILING_EMULATOR`: it runs each test over SSH on the target started by
`start-qemu.sh`. For this the build must have the same path on the host as on the
target, therefore CI builds in `/data`, the writable partition of the target.
