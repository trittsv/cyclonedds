# VxWorks port

Wind River provides VxWorks SDKs that include a ready-to-use VxWorks kernel. These were
tried with the SDKs of VxWorks 26.09 for `QEMU (x86-64)` and `Raspberry Pi 4`. Check that the
license of the SDK allows your use.

## Installing the VxWorks SDK

[1]: https://labs.windriver.com/vxworks-sdk/#read
[2]: https://forums.windriver.com/t/vxworks-software-development-kit-sdk/43

 * Download the [VxWorks SDK][2] and extract the archive.

```bash
$ wget https://d13321s3lxgewa.cloudfront.net/wrsdk-vxworks7-qemu-1.18.0.tar.bz2
$ tar xvfj wrsdk-vxworks7-qemu-1.18.0.tar.bz2
```

> The SDK requires that `/bin/sh` is `bash`, which isn't the case on Debian and Ubuntu.

## Building `idlc`

Build `idlc` on your PC and install it to `/usr/local`. It will be used later to build the `examples`.

```bash
$ cd cyclonedds
$ mkdir build
$ cd build
$ cmake ..
$ make install
```

## Building Eclipse Cyclone DDS

[3]: https://d13321s3lxgewa.cloudfront.net/downloads/wrsdk-vxworks7-docs/2403/README_qemu.html

 * Run the following commands to set up the *VxWorks Development Environment* and build the project.

```bash
$ source <path/to/VxWorks/SDK>/sdkenv.sh
```

```bash
$ cd cyclonedds
$ mkdir build.vxworks
$ cd build.vxworks
$ cmake .. -DCMAKE_TOOLCHAIN_FILE=$WIND_SDK_HOME/vxsdk/sysroot/mk/rtp.toolchain.cmake \
  -DBUILD_EXAMPLES=ON -DCMAKE_PREFIX_PATH=/usr/local
$ cmake --build .
```

## Settings for applications

 * The stack of a thread is only 20 kB by default, which is not enough for the threads of
   Cyclone DDS. A larger size for all threads of a process can be set with an environment
   variable. The stack of the main thread is set in the kernel shell.
```
-> rtpSpStackSize=0x100000
-> cmd
[vxWorks *]# set env "PTHREAD_STACK_SIZE_DEFAULT=0x80000"
```

 * The resolution of the clock is a tick, by default there are 60 per second. Samples
   written within the same tick get the same source timestamp. The rate can be changed in the
   kernel shell, the kernel for the Raspberry Pi 4 supports 200 but not 500.
```
-> sysClkRateSet(1000)
```

 * Not all kernels include the shared libraries of VxWorks. If a program doesn't start because
   `libc.so.1` is missing, copy the libraries in `vxsdk/sysroot/usr/lib/common` of the SDK to a
   directory in `LD_LIBRARY_PATH`.

 * A process can have about 65000 mutexes and condition variables at the same time. Each
   participant needs about 18 of them until it is completely cleaned up, which happens in the
   background after deleting it.

## Running the tests

`run-tests.py` creates a disk image with the tests, starts VxWorks in `QEMU` and runs the tests
there. It needs `mkfs.vfat` and `mcopy` (packages `dosfstools` and `mtools`).

 * Build with `-DBUILD_TESTING=ON`.
 * Run the tests with the kernel in the SDK.

```bash
$ ports/vxworks/run-tests.py $WIND_SDK_HOME/vxsdk/bsps/*/vxWorks build.vxworks
```

For the `Raspberry Pi 4` the kernel is `uVxWorks` instead, and a [patched QEMU][4] is needed. The
tests are much slower there because it can't use KVM. Tests can be skipped by adding a regular
expression for their names.

[4]: https://github.com/razr/qemu-raspi4-deb

## Deploying `examples`

 * Configure the `tap0` interface.

```bash
$ sudo apt-get install uml-utilities
$ sudo tunctl -u $USER -t tap0
$ sudo ifconfig tap0 192.168.200.254 up
```

 * Install `QEMU`.

```bash
$ sudo apt-get install qemu-system
$ qemu-system-x86_64 --version
QEMU emulator version 6.2.0 (Debian 1:6.2+dfsg-2ubuntu6.2)
Copyright (c) 2003-2021 Fabrice Bellard and the QEMU Project developers
```

 * Create `cyclonedds.xml`.

```bash
$ cd build.vxworks
$ cat <<EOF > cyclonedds.xml
<CycloneDDS>
  <Domain id="any">
    <General>
      <Interfaces>
        <NetworkInterface address="127.0.0.1"></NetworkInterface>
      </Interfaces>
    </General>
  </Domain>
</CycloneDDS>
EOF
``` 
 
 
 * Launch `QEMU` with USB storage attached.
 
```bash
$ cd build.vxworks
qemu-system-x86_64 -m 512M -kernel $WIND_SDK_HOME/vxsdk/bsps/*/vxWorks \
  -net nic -net tap,ifname=tap0,script=no,downscript=no -display none -serial mon:stdio \
  -append "bootline:fs(0,0)host:vxWorks h=192.168.200.254 e=192.168.200.1 g=192.168.200.254 u=target pw=vxTarget o=gei0" \
  -usb -device usb-ehci,id=ehci -device usb-storage,drive=fat32 -drive file=fat:rw:`pwd`,id=fat32,format=raw,if=none
```

 * Run `HelloworldPublisher`.
 
```
-> cmd
[vxWorks *]# cd /bd0a/bin/
[vxWorks *]# set env LD_LIBRARY_PATH="/bd0a/lib"
[vxWorks *]# set env CYCLONEDDS_URI="/bd0a/cyclonedds.xml"
[vxWorks *]# ./HelloworldPublisher
=== [Publisher]  Waiting for a reader to be discovered ...
=== [Publisher]  Writing : Message (1, Hello World)
```

 * Use `telnet` to connect to `QEMU` and run `HelloworldSubscriber`.
 
```
$ telnet 192.168.200.1

-> cmd
[vxWorks *]# cd /bd0a/bin/
[vxWorks *]# set env LD_LIBRARY_PATH="/bd0a/lib"
[vxWorks *]# set env CYCLONEDDS_URI="/bd0a/cyclonedds.xml"
[vxWorks *]# ./HelloworldSubscriber
=== [Subscriber] Waiting for a sample ...
=== [Subscriber] Received : Message (1, Hello World)
```

 * To exit `QEMU` type `Ctrl-A X`.

