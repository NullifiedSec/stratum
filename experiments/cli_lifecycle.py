#!/usr/bin/env python3
"""Exercise the C++ loop and device-mapper backend in a disposable guest."""
import hashlib
import pathlib

provision_script = pathlib.Path(__file__).with_name('cli_provisioning.py')
prefix = provision_script.read_text().split('origin=$(losetup', 1)[0]
exec(compile(prefix + "'''\n", str(provision_script), 'exec'))
lifecycle = fs_script.parent.parent / 'build' / 'cli' / 'stratum-lifecycle-guest'
if not lifecycle.is_file():
    sys.exit('Build the CLI and test binaries first')
binary(lifecycle, '/usr/bin/stratum-lifecycle-guest')
expected_hash = hashlib.sha256(bytes(i % 251 for i in range(4096)) * 2048).hexdigest()
init += r'''
stratum-lifecycle-guest
origin=$(losetup --find --show --read-only --direct-io=on /bulk/stratum-origin/origin.img)
e2fsck -fn "$origin"
fsctl attachro ext4 "$origin" /game
actual=$(sha256sum /game/payload)
echo EXPECTED "EXPECTED_HASH  /game/payload"
echo RECOVERED "$actual"
test "$actual" = "EXPECTED_HASH  /game/payload"
fsctl detach /game
losetup -d "$origin"
fsctl detach /fast
fsctl detach /bulk
echo LAB_SUCCESS
trap - EXIT
poweroff -f
'''.replace('EXPECTED_HASH', expected_hash)
suffix = fs_script.read_text().split("(root/'init').write_text", 1)[1]
suffix = "(root/'init').write_text" + suffix
suffix = suffix.replace("256<<20", "2048<<20")
suffix = suffix.replace("panic=-1", "panic=-1 stratum.lifecycle_test=1")
suffix = suffix.replace("filesystem.log", "lifecycle.log")
exec(compile(suffix, str(fs_script), 'exec'))
