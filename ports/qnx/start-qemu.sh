#!/bin/bash
#
# Creates a QNX image in the given (new) directory, starts it in QEMU and waits
# until it can be reached with "ssh -F <directory>/ssh_config qnx". Requires the
# environment of the QNX SDP.
#
set -e -o pipefail

if [[ $# -ne 1 ]]; then
  echo "usage: $0 <directory>" >&2
  exit 2
fi
mkdir -p "$1"
cd "$1"

ssh-keygen -q -t ed25519 -N '' -f "$PWD/id_ed25519"
cat > ssh_config <<EOT
Host qnx
  HostName 127.0.0.1
  Port 5500
  User root
  IdentityFile "$PWD/id_ed25519"
  IdentitiesOnly yes
  BatchMode yes
  ConnectTimeout 5
  StrictHostKeyChecking no
  UserKnownHostsFile /dev/null
  LogLevel ERROR
EOT

# mkqnximage requires an empty directory
mkdir image
cd image
mkqnximage --build --type=qemu --arch=x86_64 --hostname=qnx --ip=dhcp \
  --ssh-ident="$PWD/../id_ed25519.pub" --sys-size=1000 --data-size=2000 --data-inodes=40000

qemu-system-x86_64 \
  -smp 4 \
  -enable-kvm \
  -cpu max \
  -m 4G \
  -drive file=output/disk-qemu.vmdk,if=ide,id=drv0 \
  -netdev user,id=net0,hostfwd=tcp:127.0.0.1:5500-:22 \
  -device virtio-net-pci,netdev=net0 \
  -kernel output/ifs.bin \
  -object rng-random,filename=/dev/urandom,id=rng0 \
  -device virtio-rng-pci,rng=rng0 \
  -serial file:output/serial.log \
  -monitor none \
  -display none \
  -pidfile output/qemu.pid \
  -daemonize

for _ in {1..60}; do
  if ssh -n -F ../ssh_config qnx uname -a; then
    exit 0
  fi
  sleep 2
done
echo 'QNX did not start, output of the serial port:' >&2
cat output/serial.log >&2
exit 1
