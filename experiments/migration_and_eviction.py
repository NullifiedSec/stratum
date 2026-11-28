#!/usr/bin/env python3
"""Guest-only migration and aging tests."""
import pathlib
src=pathlib.Path(__file__).with_name('block_size_and_recovery.py')
prefix=src.read_text().split("vm('adaptive',bench_script",1)[0]
prefix=prefix.replace("'--foreground','150'","'--foreground','220'")
exec(compile(prefix,str(src),'exec'))
body='''
bench seed /dev/vda
test "$(cat /sys/block/vdd/size)" = 32768
test "$(cat /sys/block/vde/size)" = 32768
test "$(cat /sys/block/vdf/size)" = 32768
test "$(cat /sys/block/vdg/size)" = 32768
test "$(cat /sys/block/vdh/size)" = 32768
test "$(cat /sys/block/vdi/size)" = 32768
trial() {
 echo THRESHOLD "$3"
 create_cache "$1" "$2" 128
 dmsetup message hybrid 0 migration_threshold "$3"
 for phase in A A B B; do
  bench "$phase" /dev/mapper/hybrid
  dmsetup status hybrid
 done
 dmsetup --noudevsync --noudevrules remove hybrid
}
trial vdb vdc 512
trial vdd vde 2048
trial vdf vdg 8192
echo AGING
create_cache vdh vdi 128
for phase in A A B B; do
 bench "$phase" /dev/mapper/hybrid
 dmsetup status hybrid
done
i=0
while test "$i" -lt 26; do
 i=$((i+1))
 echo AGING_ROUND "$i"
 bench C /dev/mapper/hybrid
 dmsetup status hybrid
 sleep 5
done
bench A /dev/mapper/hybrid
dmsetup status hybrid
dmsetup --noudevsync --noudevrules remove hybrid
dmsetup --noudevsync --noudevrules remove slow
finish
'''
vm('aging',body,[n for n,_ in images])
print('AGING_SUCCESS',base,flush=True)
