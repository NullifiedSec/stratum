#!/usr/bin/env python3
"""Physical tier pressure, changing locality and writethrough verification."""
import pathlib
src = pathlib.Path(__file__).with_name("physical_tiers.py")
source = src.read_text()
# Reuse device validation, disposable files and guest builder.
prefix = source.split('init = """', 1)[0]
prefix = prefix.replace('block_size_and_recovery.c', 'physical_pressure.c')
prefix = prefix.replace('"origin.raw", 128', '"origin.raw", 256').replace('"ssd.raw", 128', '"ssd.raw", 256')
exec(compile(prefix, str(src), 'exec'))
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
test "$(cat /sys/block/vda/size)" = 524288
test "$(cat /sys/block/vdb/size)" = 65536
test "$(cat /sys/block/vdc/size)" = 32768
test "$(cat /sys/block/vdd/size)" = 524288
bench seed /dev/vda
bench seed /dev/vdd
echo CONFIG usb
for phase in A A B B C C A; do bench "$phase" /dev/vda; done
echo CONFIG ssd
for phase in A A B B C C A; do bench "$phase" /dev/vdd; done
echo CONFIG hybrid
dmsetup --noudevsync --noudevrules create hybrid --table "0 524288 cache /dev/vdc /dev/vdb /dev/vda 512 2 writethrough no_discard_passdown smq 0"
dmsetup mknodes
for phase in A A B B C C A; do
    bench "$phase" /dev/mapper/hybrid
    dmsetup status hybrid
done
echo CONFIG writes
bench write /dev/mapper/hybrid
dmsetup status hybrid
bench verify /dev/mapper/hybrid
dmsetup --noudevsync --noudevrules remove hybrid
bench verify /dev/vda
echo ORIGIN_WRITE_OK
echo LAB_SUCCESS
trap - EXIT
poweroff -f
'''
suffix = '(root / "init").write_text' + source.split('(root / "init").write_text', 1)[1]
suffix = suffix.replace('"240"', '"420"').replace('physical-tiers.log', 'physical-pressure.log')
exec(compile(suffix, str(src), 'exec'))
