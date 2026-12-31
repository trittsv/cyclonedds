#!/usr/bin/env python3
"""
Runs the tests of a build for VxWorks in QEMU.

The kernel and the tests are controlled through the serial console. The tests are
run per suite, with the files on a FAT disk image, because starting a process takes
much longer than running most of the tests.

The configuration of QEMU is based on the one used by Wind River for ROS 2, see
https://github.com/Wind-River/vxworks7-ros2-build/tree/master/tests

usage: run-tests.py <kernel> <build directory> [<regex of test names to skip>]
"""
import collections
import glob
import json
import os
import re
import select
import shutil
import subprocess
import sys
import tempfile
import time

PROMPT = '[vxWorks *]# '
SOURCE_DIR = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
BOOT_TIMEOUT = 120
SUITE_TIMEOUT = 900


class Target:
    def __init__(self, kernel, image):
        if os.path.basename(kernel) == 'uVxWorks':
            # Raspberry Pi 4, this needs the fixes in https://github.com/razr/qemu-raspi4-deb
            self.disk = '/sd0'
            self.clock_rate = 200  # it doesn't support 500
            self.args = [
                'qemu-system-aarch64-raspi4', '-machine', 'raspi4b', '-smp', '4', '-m', '2G',
                '-kernel', kernel, '-dtb', os.path.join(os.path.dirname(kernel), 'rpi-4b.dtb'),
                '-append', 'fs(0,0)host:vxWorks h=10.0.2.2 e=10.0.2.15:ffffff00 g=10.0.2.2 '
                           'u=target pw=vxTarget o=genet0 f=0x0',
                '-nic', 'user,model=bcm2838-genet', '-drive', f'file={image},format=raw,if=sd',
                '-display', 'none', '-serial', 'null', '-serial', 'stdio', '-monitor', 'none']
        else:
            kvm = os.access('/dev/kvm', os.W_OK)
            self.disk = '/ata0'
            self.clock_rate = 1000
            self.args = [
                'qemu-system-x86_64', '-machine', 'q35', '-smp', '4', '-m', '2G',
                *(['-enable-kvm', '-cpu', 'Nehalem'] if kvm else ['-cpu', 'max']),
                '-kernel', kernel,
                '-append', 'bootline:fs(0,0)host:/vxWorks h=10.0.2.2 e=10.0.2.15 '
                           'u=target pw=vxTarget o=gei0',
                '-nic', 'user', '-device', 'ich9-ahci,id=ahci', '-device', 'ide-hd,drive=disk,bus=ahci.0',
                '-drive', f'file={image},id=disk,format=raw,if=none',
                '-display', 'none', '-serial', 'stdio', '-monitor', 'none']
        self.process = None

    def start(self):
        self.process = subprocess.Popen(self.args, stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.boot_log = self.read_until('-> ', BOOT_TIMEOUT)
        source_root = '/' + SOURCE_DIR.split('/')[1]
        for command in (
                # Stack of the main thread, the default is too small for some of the tests
                'rtpSpStackSize=0x100000',
                # The resolution of the clock is a tick, the default is 60 per second
                f'sysClkRateSet({self.clock_rate})',
                # Some tests use files in the source directory
                f'symlink("{self.disk}{source_root}", "{source_root}")'):
            self.write(command)
            print(command, self.read_until('-> ', 30), flush=True)
        self.write('cmd')
        self.read_until(PROMPT, 30)
        self.run(f'cd {self.disk}/bin')
        self.run(f'set env "LD_LIBRARY_PATH={self.disk}/lib"')
        self.run(f'set env "CYCLONEDDS_URI={self.disk}/cyclonedds.xml"')
        # Stack of the other threads, the default is 20 kB
        self.run('set env "PTHREAD_STACK_SIZE_DEFAULT=0x80000"')

    def stop(self):
        self.process.kill()
        self.process.wait()

    def write(self, line):
        # The first characters are lost if the shell is still writing
        while select.select([self.process.stdout], [], [], 0.2)[0]:
            if not os.read(self.process.stdout.fileno(), 65536):
                break
        self.process.stdin.write(line.encode() + b'\r')
        self.process.stdin.flush()

    def read_until(self, text, timeout):
        output = b''
        end = time.monotonic() + timeout
        while not output.endswith(text.encode()):
            ready, _, _ = select.select([self.process.stdout], [], [], max(0, end - time.monotonic()))
            data = os.read(self.process.stdout.fileno(), 65536) if ready else b''
            if not data:
                raise TimeoutError(output.decode(errors='replace'))
            output += data
        return output.decode(errors='replace').replace('\r', '')

    def run(self, command, timeout=30):
        self.write(command)
        return self.read_until(PROMPT, timeout)


def get_suites(build_dir, skip):
    """Returns the names of the tests and whether some are skipped for each executable and suite"""
    output = subprocess.check_output(['ctest', '--show-only=json-v1'], cwd=build_dir)
    suites = collections.OrderedDict()
    for test in json.loads(output)['tests']:
        command = test.get('command', [])
        if '-s' not in command or '-t' not in command:
            continue
        suite = command[command.index('-s') + 1]
        name = command[command.index('-t') + 1]
        entry = suites.setdefault((os.path.basename(command[0]), suite), [[], False])
        if skip and re.search(skip, test['name']):
            entry[1] = True
        else:
            entry[0].append(name)
    return suites


def get_runs(suites):
    for (executable, suite), (tests, some_skipped) in suites.items():
        for names in [[name] for name in tests] if some_skipped else [tests]:
            yield executable, suite, names


def create_image(kernel, build_dir, image):
    with tempfile.TemporaryDirectory() as root:
        for name in ('bin', 'lib'):
            shutil.copytree(os.path.join(build_dir, name), os.path.join(root, name))
        # Not all kernels contain the libraries of the SDK
        sysroot = os.path.join(os.path.dirname(kernel), '..', '..', 'sysroot')
        for name in glob.glob(f'{sysroot}/usr/lib/common/lib*.so.*'):
            shutil.copy(name, os.path.join(root, 'lib'))
        for name in glob.glob(f'{SOURCE_DIR}/src/**/tests/*.xml', recursive=True):
            os.makedirs(root + os.path.dirname(name), exist_ok=True)
            shutil.copy(name, root + name)
        with open(os.path.join(root, 'cyclonedds.xml'), 'w') as f:
            f.write('<CycloneDDS><Domain id="any"><General><Interfaces>'
                    '<NetworkInterface address="127.0.0.1"/>'
                    '</Interfaces></General></Domain></CycloneDDS>\n')
        subprocess.check_call(['truncate', '-s', '1G', image])
        subprocess.check_call(['mkfs.vfat', '-F', '32', image], stdout=subprocess.DEVNULL)
        subprocess.check_call(['mcopy', '-s', '-i', image] +
                              [os.path.join(root, name) for name in os.listdir(root)] + ['::'])


def main():
    kernel, build_dir = sys.argv[1:3]
    skip = sys.argv[3] if len(sys.argv) > 3 else None
    suites = get_suites(build_dir, skip)
    passed, failed = 0, []

    with tempfile.TemporaryDirectory() as tmp:
        image = os.path.join(tmp, 'disk.img')
        create_image(kernel, build_dir, image)
        target = Target(kernel, image)
        try:
            target.start()
            for executable, suite, tests in get_runs(suites):
                command = f'{target.disk}/bin/{executable} -s {suite}'
                if len(tests) == 1:
                    command += f' -t {tests[0]}'
                try:
                    output = target.run(command, SUITE_TIMEOUT)
                except TimeoutError as e:
                    output = f'{e}\n*** timeout'
                    target.stop()
                    target.start()
                failures = re.findall(rf'^- {re.escape(suite)} (\S+)$', output, re.M)
                summary = re.search(r'^tests: pass (\d+) fail (\d+)', output, re.M)
                if not summary:
                    failures = [tests[0] if len(tests) == 1 else '(did not finish)']
                elif int(summary[1]) + int(summary[2]) != len(tests):
                    failures.append('(wrong number of tests)')
                print(f'{"FAILED" if failures else "passed"}: {executable} {suite} ({len(tests)} tests)', flush=True)
                if failures:
                    failed += [f'{suite} {name}' for name in failures]
                    print(output, flush=True)
                else:
                    passed += len(tests)
        finally:
            target.stop()

    print(f'{passed} tests passed, {len(failed)} failures')
    for name in failed:
        print(f'  {name}')
    return 1 if failed or passed == 0 else 0


if __name__ == '__main__':
    sys.exit(main())
