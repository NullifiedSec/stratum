#!/usr/bin/env python3
"""Exercise open, status and close in separate guest CLI processes."""
import pathlib

provision_script = pathlib.Path(__file__).with_name('cli_provisioning.py')
prefix = provision_script.read_text().split('origin=$(losetup', 1)[0]
exec(compile(prefix + "'''\n", str(provision_script), 'exec'))
for tool in ['mv', 'cp', 'chmod']:
    binary(shutil.which(tool), '/usr/bin/' + tool)

init += r'''
dir=/bulk/stratum-origin
test "$(stratum status "$dir")" = Closed
test "$(stratum close "$dir")" = Closed
existing=$(losetup --find --show --direct-io=on "$dir/origin.img")
if stratum open "$dir"; then echo unexpected_success; exit 1; fi
losetup -d "$existing"
echo EXTERNAL_LOOP_OK
opened=$(stratum open "$dir")
echo "$opened"
device=\${opened#Open: }
test -b "$device"
test "$(stratum status "$dir")" = "$opened"
test "$(stratum open "$dir")" = "$opened"
echo DUPLICATE_OPEN_OK

# Only the disposable guest harness formats the newly provisioned volume.
mkfs.ext4 -q "$device"
fsctl attach ext4 "$device" /game
dd if=/dev/urandom of=/game/payload bs=1M count=8
sync
expected=$(sha256sum /game/payload)
if stratum close "$dir"; then echo unexpected_success; exit 1; fi
test "$(stratum status "$dir")" = "$opened"
test "$(sha256sum /game/payload)" = "$expected"
echo BUSY_CLOSE_OK
fsctl detach /game

# Substitute a different inode with the same size; the live table must not be removed.
mv /fast/stratum-cache/cache.img /fast/stratum-cache/original.img
fallocate -l 16M /fast/stratum-cache/cache.img
chmod 600 /fast/stratum-cache/cache.img
if err=$(stratum close "$dir" 2>&1); then echo unexpected_success; exit 1; fi
echo "$err"
echo "$err" | grep -q 'Backing file volume identity mismatch'
rm /fast/stratum-cache/cache.img
cp -a /fast/stratum-cache/original.img /fast/stratum-cache/cache.img
if err=$(stratum close "$dir" 2>&1); then echo unexpected_success; exit 1; fi
echo "$err"
echo "$err" | grep -q 'Active mapping does not match its backing files'
rm /fast/stratum-cache/cache.img
mv /fast/stratum-cache/original.img /fast/stratum-cache/cache.img
test "$(stratum status "$dir")" = "$opened"
echo IDENTITY_MISMATCH_OK

test "$(stratum close "$dir")" = Closed
test "$(stratum status "$dir")" = Closed
for f in /sys/block/loop*/loop/backing_file; do test ! -e "$f"; done
for f in /sys/block/dm-*; do test ! -e "$f"; done
echo CLEAN_CLOSE_OK

opened=$(stratum open "$dir")
device=\${opened#Open: }
fsctl attach ext4 "$device" /game
test "$(sha256sum /game/payload)" = "$expected"
fsctl detach /game
test "$(stratum close "$dir")" = Closed
echo REOPEN_OK

origin=$(losetup --find --show --read-only --direct-io=on "$dir/origin.img")
e2fsck -fn "$origin"
fsctl attachro ext4 "$origin" /game
actual=$(sha256sum /game/payload)
echo EXPECTED "$expected"
echo RECOVERED "$actual"
test "$actual" = "$expected"
fsctl detach /game
losetup -d "$origin"
fsctl detach /fast
fsctl detach /bulk
echo LAB_SUCCESS
trap - EXIT
poweroff -f
'''
suffix = fs_script.read_text().split("(root/'init').write_text", 1)[1]
suffix = "(root/'init').write_text" + suffix
suffix = suffix.replace("256<<20", "2048<<20")
suffix = suffix.replace("panic=-1", "panic=-1 stratum.lifecycle_test=1")
suffix = suffix.replace("filesystem.log", "cross-process.log")
exec(compile(suffix, str(fs_script), 'exec'))
