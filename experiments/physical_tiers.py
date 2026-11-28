#!/usr/bin/env python3
"""Compare USB-backed and SSD-backed guest block I/O without passing through devices."""
import argparse
import pathlib
import os
import shutil
import stat
import subprocess
import sys
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("slow_dir", type=pathlib.Path, help="Existing writable directory on removable storage")
args = parser.parse_args()
slow = args.slow_dir.resolve(strict=True)
home = pathlib.Path.home().resolve(strict=True)
if not slow.is_dir() or not os.access(slow, os.W_OK | os.X_OK):
    sys.exit("Slow directory must exist and be writable")
if slow.stat().st_dev == home.stat().st_dev:
    sys.exit("Slow directory is on the same filesystem as home")
if shutil.disk_usage(slow).free < 512 * 1024**2:
    sys.exit("At least 512 MiB free space is required on slow storage")
# Require an actual mounted removable block filesystem, not a fallback directory.
device = subprocess.check_output(
    ["findmnt", "-n", "-o", "SOURCE", "-T", str(slow)], text=True).strip()
if not device.startswith("/dev/") or not stat.S_ISBLK(os.stat(device).st_mode):
    sys.exit("Expected a mounted block filesystem on removable storage")
parent = subprocess.check_output(
    ["lsblk", "-dn", "-o", "PKNAME", device], text=True).strip()
disk = "/dev/" + parent if parent else device
if subprocess.check_output(["lsblk", "-dn", "-o", "TRAN,RM", disk], text=True).split() != ["usb", "1"]:
    sys.exit("Expected a removable USB disk")

src = pathlib.Path(__file__).with_name("cache_capacity.py")
exec(compile(src.read_text().split("code = r'''", 1)[0], str(src), "exec"))
slow_lab = pathlib.Path(tempfile.mkdtemp(prefix="stratum-pilot-", dir=slow))
print("USB_LAB_DIR=" + str(slow_lab), flush=True)
code = pathlib.Path(__file__).with_name("block_size_and_recovery.c")
subprocess.run(["gcc", "-O2", "-Wall", "-Wextra", "-Werror", "-pthread",
                str(code), "-o", str(base / "bench")], check=True)
binary(base / "bench", "/usr/bin/bench")
images = [(slow_lab / "origin.raw", 128), (base / "cache.raw", 32),
          (base / "metadata.raw", 16), (base / "ssd.raw", 128)]
for path, mib in images:
    with path.open("xb") as f:
        if path.parent == base:
            subprocess.run(["chattr", "+C", str(path)], check=True)
        f.truncate(mib << 20)
        f.flush()
        os.fsync(f.fileno())
    if not stat.S_ISREG(path.stat().st_mode):
        sys.exit("Only new regular backing files are allowed")
init = """#!/bin/sh
export PATH=/bin:/usr/bin:/sbin
export DM_DISABLE_UDEV=1
set -e
trap 'echo LAB_FAILURE; poweroff -f' EXIT
bench guest-bootstrap
mkdir -p /dev/mapper
"""
for i in range(len(modules)):
    init += f"insmod /modules/{i}.ko\n"
init += r'''
test "$(cat /sys/block/vda/size)" = 262144
test "$(cat /sys/block/vdb/size)" = 65536
test "$(cat /sys/block/vdc/size)" = 32768
test "$(cat /sys/block/vdd/size)" = 262144
bench seed /dev/vda
bench seed /dev/vdd
echo CONFIG usb
for phase in A A A scan; do bench "$phase" /dev/vda; done
echo CONFIG ssd
for phase in A A A scan; do bench "$phase" /dev/vdd; done
echo CONFIG hybrid
dmsetup --noudevsync --noudevrules create hybrid --table "0 262144 cache /dev/vdc /dev/vdb /dev/vda 512 2 writethrough no_discard_passdown smq 0"
dmsetup mknodes
for phase in A A A A A scan; do
    bench "$phase" /dev/mapper/hybrid
    dmsetup status hybrid
done
dmsetup --noudevsync --noudevrules remove hybrid
bench scan /dev/vda
echo LAB_SUCCESS
trap - EXIT
poweroff -f
'''
(root / "init").write_text(init)
(root / "init").chmod(0o755)
archive = base / "initramfs.cpio"
with archive.open("wb") as f:
    subprocess.run(["bash", "-o", "pipefail", "-c",
                    "find . -print0 | cpio --null -o -H newc --owner=0:0 --quiet"],
                   cwd=root, stdout=f, check=True)
cmd = ["timeout", "--foreground", "240", "qemu-system-x86_64", "-nodefaults",
       "-no-reboot", "-machine", "q35,accel=kvm", "-cpu", "host", "-m", "512",
       "-smp", "2", "-display", "none", "-serial", "stdio", "-monitor", "none",
       "-nic", "none", "-kernel", str(kernel), "-initrd", str(archive),
       "-append", "console=ttyS0 rdinit=/init quiet loglevel=4 panic=-1"]
for i, (path, _) in enumerate(images):
    cmd += ["-drive", f"if=virtio,index={i},format=raw,file={str(path).replace(',', ',,')},cache=none"]
ok = False
with (base / "physical-tiers.log").open("w") as log:
    proc = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True, bufsize=1)
    for line in proc.stdout:
        print(line, end="", flush=True)
        log.write(line)
        log.flush()
        ok |= line.strip() == "LAB_SUCCESS"
    rc = proc.wait()
print("PHYSICAL_EXIT", rc, base, flush=True)
if rc or not ok:
    sys.exit("Physical tier experiment failed")
