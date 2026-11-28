#!/usr/bin/env python3
"""Test the full CLI workflow and failure boundaries inside an isolated VM."""
import pathlib

provision_script = pathlib.Path(__file__).with_name('cli_provisioning.py')
prefix = provision_script.read_text().split('mkdir /fast/stratum-cache', 1)[0]
exec(compile(prefix + "'''\n", str(provision_script), 'exec'))
for tool in ['chmod', 'mv', 'getfattr', 'setfattr', 'fstrim', 'ln']:
    binary(shutil.which(tool), '/usr/bin/' + tool)

init += r'''
mkdir /bulk/unsafe
chmod 777 /bulk/unsafe
if stratum create /bulk/unsafe /fast 128M 16M; then exit 1; fi
test ! -e /bulk/unsafe/stratum-origin
test ! -e /fast/stratum-cache
echo PRIVILEGE_PATH_OK
ln -s /bulk /alias
if stratum create /alias /fast 128M 16M; then exit 1; fi
test ! -e /bulk/stratum-origin
test ! -e /fast/stratum-cache
echo SYMLINK_REJECTION_OK

dir=/bulk/stratum-origin
target=$dir/data
stratum create /bulk /fast 128M 16M
test -d "$target/lost+found"
test "$(stat -c %b "$dir/origin.img")" -ge 262144
fstrim "$target"
test "$(stat -c %b "$dir/origin.img")" -ge 262144
echo RESERVATION_OK
test "$(stratum open "$dir")" = "Open: $target"
dd if=/dev/urandom of="$target/payload" bs=1M count=8
sync
expected=$(sha256sum "$target/payload")
if stratum create /bulk /fast 128M 16M; then exit 1; fi
test "$(sha256sum "$target/payload")" = "$expected"
echo CREATE_OK

stats=$(stratum status "$dir")
echo "$stats"
echo "$stats" | grep -qx 'Filesystem: mounted'
echo "$stats" | grep -q '^Cache blocks: [0-9]*/[0-9]*$'
echo "$stats" | grep -q '^Read hit rate: '
echo "$stats" | grep -q '^Dirty blocks: 0$'
echo "$stats" | grep -Fx 'Cache health: rw (no needs_check flag)'
echo STATISTICS_OK

# A process with its cwd in the volume prevents a normal unmount.
(
 cd "$target"
 if stratum close "$dir"; then exit 1; fi
 test "$(sha256sum "$target/payload")" = "$expected"
)
echo BUSY_CLOSE_OK
test "$(stratum close "$dir")" = Closed
test ! -e "$target/payload"
echo CLEAN_CLOSE_OK

# A nonempty mountpoint must never be hidden by mounting over it.
echo sentinel >"$target/sentinel"
if stratum open "$dir"; then exit 1; fi
test "$(cat "$target/sentinel")" = sentinel
rm "$target/sentinel"
echo MOUNTPOINT_OK

# A missing initialization marker must not trigger formatting.
id=$(getfattr --only-values -n user.stratum.formatted "$dir/volume.conf")
setfattr -x user.stratum.formatted "$dir/volume.conf"
if stratum open "$dir"; then exit 1; fi
setfattr -n user.stratum.formatted -v "$id" "$dir/volume.conf"
echo NO_REFORMAT_OK

# An unrelated filesystem at the intended target must not be unmounted.
fsctl attach ext4 /dev/vda "$target"
if stratum close "$dir"; then exit 1; fi
test -d "$target/stratum-origin"
fsctl detach "$target"
echo FOREIGN_MOUNT_OK

test "$(stratum open "$dir")" = "Open: $target"
test "$(sha256sum "$target/payload")" = "$expected"
test "$(stratum close "$dir")" = Closed
test "$(stratum close "$dir")" = Closed
for f in /sys/block/loop*/loop/backing_file; do test ! -e "$f"; done
for f in /sys/block/dm-*; do test ! -e "$f"; done
echo REOPEN_OK

origin=$(losetup --find --show --read-only --direct-io=on "$dir/origin.img")
e2fsck -fn "$origin"
fsctl attachro ext4 "$origin" /game
actual=$(sha256sum /game/payload)
echo EXPECTED "\${expected%% *}"
echo RECOVERED "\${actual%% *}"
test "\${actual%% *}" = "\${expected%% *}"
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
suffix = suffix.replace("filesystem.log", "complete.log")
exec(compile(suffix, str(fs_script), 'exec'))
