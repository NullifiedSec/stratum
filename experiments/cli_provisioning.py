#!/usr/bin/env python3
"""Test native backing-file provisioning inside a disposable guest."""
import pathlib
fs_script=pathlib.Path(__file__).with_name('file_backed_filesystem.py')
prefix=fs_script.read_text().split("init+=r'''",1)[0]
exec(compile(prefix,str(fs_script),'exec'))
cli=fs_script.parent.parent/'build'/'cli'/'stratum'
if not cli.is_file(): sys.exit('Build the C++ CLI first')
binary(cli,'/usr/bin/stratum')
for tool in ['stat','lsattr','grep','rm','rmdir','chmod','chown']:
 binary(shutil.which(tool),'/usr/bin/'+tool)
init+=r'''
chown 0:0 /
chmod 755 /
insmod /modules/loop.ko
test "$(cat /sys/block/vda/size)" = 4194304
test "$(cat /sys/block/vdb/size)" = 4194304
mkfs.ext4 -q -F /dev/vda
mkfs.btrfs -q -f /dev/vdb
fsctl attach ext4 /dev/vda /bulk
fsctl attach btrfs /dev/vdb /fast
mkdir /fast/stratum-cache
echo sentinel >/fast/stratum-cache/existing
if stratum create /bulk /fast 128M 16M --prepare-only; then echo unexpected_success; exit 1; fi
test ! -e /bulk/stratum-origin
test "$(cat /fast/stratum-cache/existing)" = sentinel
rm /fast/stratum-cache/existing
rmdir /fast/stratum-cache
echo ROLLBACK_OK
stratum create /bulk /fast 128M 16M --prepare-only
test "$(stat -c %s /bulk/stratum-origin/origin.img)" = 134217728
test "$(stat -c %s /fast/stratum-cache/cache.img)" = 16777216
test "$(stat -c %s /fast/stratum-cache/metadata.img)" = 134217728
test "$(stat -c %a /bulk/stratum-origin/origin.img)" = 600
grep -qx state=prepared /bulk/stratum-origin/volume.conf
lsattr /fast/stratum-cache/cache.img /fast/stratum-cache/metadata.img
lsattr /fast/stratum-cache/cache.img | grep -q C
lsattr /fast/stratum-cache/metadata.img | grep -q C
if stratum create /bulk /fast 128M 16M --prepare-only; then echo unexpected_success; exit 1; fi
echo COLLISION_OK
origin=$(losetup --find --show --direct-io=on /bulk/stratum-origin/origin.img)
cache=$(losetup --find --show --direct-io=on /fast/stratum-cache/cache.img)
meta=$(losetup --find --show --direct-io=on /fast/stratum-cache/metadata.img)
for loop in "$origin" "$cache" "$meta"; do
 test "$(cat /sys/block/\${loop##*/}/loop/dio)" = 1
done
dmsetup --noudevsync --noudevrules create hybrid --table "0 262144 cache $meta $cache $origin 512 1 writethrough smq 0"
dmsetup mknodes
mkfs.ext4 -q -F /dev/mapper/hybrid
fsctl attach ext4 /dev/mapper/hybrid /game
dd if=/dev/urandom of=/game/assets bs=1M count=8
sync
expected=$(sha256sum /game/assets)
fsctl detach /game
dmsetup --noudevsync --noudevrules remove hybrid
e2fsck -fn "$origin"
fsctl attachro ext4 "$origin" /game
actual=$(sha256sum /game/assets)
echo EXPECTED "$expected"
echo RECOVERED "$actual"
test "$actual" = "$expected"
fsctl detach /game
losetup -d "$meta" "$cache" "$origin"
fsctl detach /fast
fsctl detach /bulk
echo LAB_SUCCESS
trap - EXIT
poweroff -f
'''
suffix=fs_script.read_text().split("(root/'init').write_text",1)[1]
suffix="(root/'init').write_text"+suffix
suffix=suffix.replace("256<<20","2048<<20")
suffix=suffix.replace("panic=-1", "panic=-1 stratum.lifecycle_test=1")
exec(compile(suffix,str(fs_script),'exec'))
