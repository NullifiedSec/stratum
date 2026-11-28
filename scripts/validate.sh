#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."

cmake -S . -B build/cli -DCMAKE_BUILD_TYPE=Release
cmake --build build/cli --parallel
ctest --test-dir build/cli --output-on-failure

python3 -W error::SyntaxWarning -m py_compile experiments/*.py
mkdir -p build
for source in experiments/*.c; do
    gcc -std=gnu17 -O2 -Wall -Wextra -Werror -pthread "$source" -o "build/$(basename "$source" .c)"
done

for log in results/{01-basic,02-pressure,adaptive,aging,reboot,crash-reopen,cache-absent,filesystem}.log; do
    grep -qx LAB_SUCCESS "$log"
done
grep -qx CRASH_READY results/interruption.log
if grep -qiE 'LAB_FAILURE|mismatch block' results/*.log; then
    echo "Unexpected failure marker in archived results" >&2
    exit 1
fi
expected=$(awk '/^EXPECTED / {print $2}' results/filesystem.log)
recovered=$(awk '/^RECOVERED / {print $2}' results/filesystem.log)
test -n "$expected"
test "$expected" = "$recovered"
grep -qx LAB_SUCCESS results/cli-provisioning.log
grep -qx ROLLBACK_OK results/cli-provisioning.log
grep -qx COLLISION_OK results/cli-provisioning.log
expected=$(awk '/^EXPECTED / {print $2}' results/cli-provisioning.log)
recovered=$(awk '/^RECOVERED / {print $2}' results/cli-provisioning.log)
test -n "$expected"
test "$expected" = "$recovered"
for marker in LAB_SUCCESS ALIAS_ROLLBACK_OK LOOP_ROLLBACK_OK TABLE_ROLLBACK_OK BUSY_CLOSE_OK CLEAN_CLOSE_OK REOPEN_OK; do
    grep -qx "$marker" results/cli-lifecycle.log
done
expected=$(awk '/^EXPECTED / {print $2}' results/cli-lifecycle.log)
recovered=$(awk '/^RECOVERED / {print $2}' results/cli-lifecycle.log)
test -n "$expected"
test "$expected" = "$recovered"
for marker in LAB_SUCCESS EXTERNAL_LOOP_OK DUPLICATE_OPEN_OK BUSY_CLOSE_OK IDENTITY_MISMATCH_OK CLEAN_CLOSE_OK REOPEN_OK; do
    grep -qx "$marker" results/cli-cross-process.log
done
expected=$(awk '/^EXPECTED / {print $2}' results/cli-cross-process.log)
recovered=$(awk '/^RECOVERED / {print $2}' results/cli-cross-process.log)
test -n "$expected"
test "$expected" = "$recovered"
for marker in LAB_SUCCESS PRIVILEGE_PATH_OK CREATE_OK STATISTICS_OK BUSY_CLOSE_OK CLEAN_CLOSE_OK MOUNTPOINT_OK NO_REFORMAT_OK FOREIGN_MOUNT_OK REOPEN_OK; do
    grep -qx "$marker" results/cli-complete.log
done
expected=$(awk '/^EXPECTED / {print $2}' results/cli-complete.log)
recovered=$(awk '/^RECOVERED / {print $2}' results/cli-complete.log)
test -n "$expected"
test "$expected" = "$recovered"
echo "Local validation passed."
