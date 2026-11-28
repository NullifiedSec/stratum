#!/usr/bin/env python3
"""Restart and fault tests on disposable file-backed guest disks only."""
import pathlib
import re
import threading

provision_script = pathlib.Path(__file__).with_name('cli_provisioning.py')
prefix = provision_script.read_text().split('mkdir /fast/stratum-cache', 1)[0]
exec(compile(prefix + "'''\n", str(provision_script), 'exec'))
for tool in ['mv', 'cp', 'getfattr', 'setfattr', 'cut']:
    binary(shutil.which(tool), '/usr/bin/' + tool)

setup = init
boot = setup.split('mkfs.ext4 -q -F /dev/vda', 1)[0]
boot = boot.replace('test "$(cat /sys/block/vdb/size)" = 4194304\n', '')
both = boot + 'fsctl attach ext4 /dev/vda /bulk\nfsctl attach btrfs /dev/vdb /fast\n'
origin_only = boot + 'fsctl attach ext4 /dev/vda /bulk\n'
for name in ['bulk.raw', 'fast.raw']:
    with (base / name).open('xb') as f:
        f.truncate(2048 << 20)

def vm(label, script, disks, crash=False):
    (root / 'init').write_text(script.replace(chr(92) + '$', '$'))
    (root / 'init').chmod(0o755)
    archive = base / (label + '.cpio')
    with archive.open('wb') as f:
        subprocess.run(['bash', '-o', 'pipefail', '-c',
                        'find . -print0 | cpio --null -o -H newc --owner=0:0 --quiet'],
                       cwd=root, stdout=f, check=True)
    cmd = ['qemu-system-x86_64', '-nodefaults', '-no-reboot', '-machine', 'q35,accel=kvm',
           '-cpu', 'host', '-m', '768', '-smp', '2', '-display', 'none', '-serial', 'stdio',
           '-monitor', 'none', '-nic', 'none', '-kernel', str(kernel), '-initrd', str(archive),
           '-append', 'console=ttyS0 rdinit=/init quiet loglevel=4 panic=-1 stratum.lifecycle_test=1']
    for i, name in enumerate(disks):
        cmd += ['-drive', f'if=virtio,index={i},format=raw,file={base/name},cache=none']
    success = False
    output = []
    print('BOOT', label, flush=True)
    with (base / (label + '.log')).open('w') as log:
        p = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, text=True, bufsize=1)
        watchdog = threading.Timer(90, p.kill)
        watchdog.start()
        try:
            for line in p.stdout:
                print(line, end='', flush=True)
                log.write(line)
                log.flush()
                output.append(line)
                if crash and line.strip() == 'CRASH_READY':
                    p.kill()
                    success = True
                    break
                if not crash and line.strip() == 'LAB_SUCCESS':
                    success = True
        finally:
            if p.poll() is None and not success:
                p.kill()
            rc = p.wait()
            watchdog.cancel()
    print('BOOT_EXIT', label, rc, flush=True)
    if not success or rc != (-9 if crash else 0):
        raise SystemExit('Failed: ' + label)
    return ''.join(output)

disks = ['bulk.raw', 'fast.raw']
first = vm('cli-crash', setup + r'''
# Force metadata allocation to fail after smaller origin and cache allocations.
mkdir /bulk/limited /fast/limited
if err=$( (trap '' XFSZ; ulimit -f 65536; stratum create /bulk/limited /fast/limited 16M 8M) 2>&1); then exit 1; fi
echo "$err"
echo "$err" | grep -q 'Allocate metadata.img'
test ! -e /bulk/limited/stratum-origin
test ! -e /fast/limited/stratum-cache
echo ALLOCATION_ROLLBACK_OK
dir=/bulk/stratum-origin
target=$dir/data
stratum create /bulk /fast 128M 16M
dd if=/dev/urandom of="$target/committed" bs=1M count=8
sync
echo EXPECTED "$(sha256sum "$target/committed")"
# Leave the filesystem mounted and the mapping active. The host kills this VM.
echo CRASH_READY
sleep 90
''', disks, True)
match = re.search(r'^EXPECTED ([0-9a-f]{64}) ', first, re.M)
if not match:
    raise SystemExit('No committed data hash')
expected = match.group(1)
vm('cli-crash-reopen', both + r'''
dir=/bulk/stratum-origin
target=$dir/data
stratum status "$dir"
stratum open "$dir"
actual=$(sha256sum "$target/committed")
echo RECOVERED "$actual"
test "\${actual%% *}" = EXPECTED_HASH
stratum close "$dir"
for f in /sys/block/loop*/loop/backing_file /sys/block/dm-*; do test ! -e "$f"; done
echo RESTART_OK
# Fill the inner ext4 filesystem, never the host or the backing filesystem.
stratum open "$dir"
if err=$(dd if=/dev/zero of="$target/fill" bs=1M count=160 2>&1); then exit 1; fi
echo "$err"
echo "$err" | grep -q 'No space left on device'
test "$(sha256sum "$target/committed")" = "$actual"
rm "$target/fill"
sync
stratum close "$dir"
echo FILESYSTEM_FULL_OK
# A missing cache file must fail closed without touching origin data.
mv /fast/stratum-cache/cache.img /fast/stratum-cache/saved.img
if stratum open "$dir"; then exit 1; fi
for f in /sys/block/loop*/loop/backing_file /sys/block/dm-*; do test ! -e "$f"; done
mv /fast/stratum-cache/saved.img /fast/stratum-cache/cache.img
echo MISSING_FILE_OK
# A correctly tagged but sparse replacement must fail the reservation check.
mv /fast/stratum-cache/cache.img /fast/stratum-cache/saved.img
cp -a /fast/stratum-cache/saved.img /fast/stratum-cache/cache.img
fallocate -p -o 0 -l 16M /fast/stratum-cache/cache.img
if err=$(stratum open "$dir" 2>&1); then exit 1; fi
echo "$err"
echo "$err" | grep -q 'lost its space reservation'
rm /fast/stratum-cache/cache.img
mv /fast/stratum-cache/saved.img /fast/stratum-cache/cache.img
test "$(stratum close "$dir")" = Closed
echo SPARSE_CLOSE_OK
echo SPARSE_REJECTION_OK
stratum open "$dir"
test "$(sha256sum "$target/committed")" = "$actual"
stratum close "$dir"
# Save the valid metadata separately and corrupt only the disposable copy.
cp -a --sparse=never --reflink=never /fast/stratum-cache/metadata.img /fast/stratum-cache/saved-meta.img
dd if=/dev/urandom of=/fast/stratum-cache/metadata.img bs=4096 count=1 conv=notrunc
if stratum open "$dir"; then exit 1; fi
for f in /sys/block/loop*/loop/backing_file /sys/block/dm-*; do test ! -e "$f"; done
echo CORRUPT_METADATA_OK
# Restore the exact pre-fault metadata for this controlled test only.
rm /fast/stratum-cache/metadata.img
mv /fast/stratum-cache/saved-meta.img /fast/stratum-cache/metadata.img
stratum open "$dir"
test "$(sha256sum "$target/committed")" = "$actual"
stratum close "$dir"
fsctl detach /fast
fsctl detach /bulk
echo LAB_SUCCESS
trap - EXIT
poweroff -f
'''.replace('EXPECTED_HASH', expected), disks)

vm('cli-unsynced-crash', both + r'''
dir=/bulk/stratum-origin
stratum open "$dir"
test "$(sha256sum "$dir/data/committed" | cut -d ' ' -f 1)" = EXPECTED_HASH
# Begin a separate unsynced workload. Its final contents are intentionally unspecified.
dd if=/dev/urandom of="$dir/data/uncommitted" bs=1M count=1
echo CRASH_READY
while :; do
    dd if=/dev/urandom of="$dir/data/uncommitted" bs=1M count=8 conv=notrunc
done
'''.replace('EXPECTED_HASH', expected), disks, True)
vm('cli-unsynced-reopen', both + r'''
dir=/bulk/stratum-origin
stratum open "$dir"
actual=$(sha256sum "$dir/data/committed")
echo RECOVERED "$actual"
test "\${actual%% *}" = EXPECTED_HASH
stratum close "$dir"
for f in /sys/block/loop*/loop/backing_file /sys/block/dm-*; do test ! -e "$f"; done
echo COMMITTED_DATA_OK
fsctl detach /fast
fsctl detach /bulk
echo LAB_SUCCESS
trap - EXIT
poweroff -f
'''.replace('EXPECTED_HASH', expected), disks)
vm('cli-cache-absent', origin_only + r'''
dir=/bulk/stratum-origin
test ! -e /dev/vdb
if stratum open "$dir"; then exit 1; fi
for f in /sys/block/loop*/loop/backing_file /sys/block/dm-*; do test ! -e "$f"; done
echo MISSING_TIER_OK
origin=$(losetup --find --show --read-only --direct-io=on "$dir/origin.img")
e2fsck -fn "$origin"
fsctl attachro ext4 "$origin" /game
actual=$(sha256sum /game/committed)
echo EXPECTED EXPECTED_HASH
echo RECOVERED "\${actual%% *}"
test "\${actual%% *}" = EXPECTED_HASH
fsctl detach /game
losetup -d "$origin"
fsctl detach /bulk
echo LAB_SUCCESS
trap - EXIT
poweroff -f
'''.replace('EXPECTED_HASH', expected), ['bulk.raw'])
# Use fresh disks for interrupted initialization, so the committed volume stays intact.
init_disks = ['init-bulk.raw', 'init-fast.raw']
for name in init_disks:
    with (base / name).open('xb') as f:
        f.truncate(2048 << 20)
vm('cli-init-interrupt', setup + r'''
mv /usr/bin/mkfs.ext4 /usr/bin/mkfs.real
cat >/usr/bin/mkfs.ext4 <<'EOF'
#!/bin/sh
/usr/bin/mkfs.real -t ext4 "$@" || exit 1
sync
echo CRASH_READY
sleep 90
EOF
chmod 755 /usr/bin/mkfs.ext4
stratum create /bulk /fast 128M 16M
exit 1
''', init_disks, True)
vm('cli-init-reopen', both + r'''
dir=/bulk/stratum-origin
stats=$(stratum status "$dir")
echo "$stats"
echo "$stats" | grep -qx 'Filesystem: uninitialized'
if err=$(stratum open "$dir" 2>&1); then exit 1; fi
echo "$err"
echo "$err" | grep -q 'automatic formatting refused'
if stratum create /bulk /fast 128M 16M; then exit 1; fi
for f in /sys/block/loop*/loop/backing_file /sys/block/dm-*; do test ! -e "$f"; done
stratum close "$dir"
echo INIT_INTERRUPTION_OK
fsctl detach /fast
fsctl detach /bulk
echo LAB_SUCCESS
trap - EXIT
poweroff -f
''', init_disks)
print('FAULT_SUITE_SUCCESS', base, flush=True)
