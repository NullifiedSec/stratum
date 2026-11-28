#!/usr/bin/env python3
"""Guest-only adaptive cache tests; never attaches host block devices."""
import pathlib, subprocess, sys, threading
src=pathlib.Path(__file__).with_name('cache_capacity.py')
# Reuse the verified initramfs builder, not its workload or launch logic.
prefix=src.read_text().split("code = r'''",1)[0]
exec(compile(prefix,str(src),'exec'))
code=pathlib.Path(__file__).with_name('block_size_and_recovery.c').read_text()
(base/'bench.c').write_text(code)
subprocess.run(['gcc','-O2','-Wall','-Wextra','-Werror','-pthread',str(base/'bench.c'),'-o',str(base/'bench')],check=True)
binary(base/'bench','/usr/bin/bench')
boot='''#!/bin/sh
export PATH=/bin:/usr/bin:/sbin
export DM_DISABLE_UDEV=1
set -e
trap 'echo LAB_FAILURE; poweroff -f' EXIT
bench guest-bootstrap
mkdir -p /dev/mapper
'''
for i in range(len(modules)): boot+=f'insmod /modules/{i}.ko\n'
boot+='''
test "$(cat /sys/block/vda/size)" = 262144
test "$(cat /sys/block/vdb/size)" = 32768
test "$(cat /sys/block/vdc/size)" = 32768
dmsetup --noudevsync --noudevrules create slow --table "0 262144 delay /dev/vda 0 5 /dev/vda 0 0"
dmsetup mknodes
create_cache() {
 dmsetup --noudevsync --noudevrules create hybrid --table "0 262144 cache /dev/$2 /dev/$1 /dev/mapper/slow $3 1 writethrough smq 0"
 dmsetup mknodes
 dmsetup status hybrid
}
finish() {
 echo LAB_SUCCESS
 trap - EXIT
 poweroff -f
}
'''
bench_script=r'''
for d in vdd vde vdf vdg vdh vdi; do test "$(cat /sys/block/$d/size)" = 32768; done
bench seed /dev/vda
echo CONFIG baseline
bench A /dev/mapper/slow
bench scan /dev/mapper/slow
for spec in 32:vdb:vdc:64 64:vdd:vde:128 256:vdf:vdg:512 prefetch:vdh:vdi:128; do
 name=\${spec%%:*}
 rest=\${spec#*:}; data=\${rest%%:*}
 rest=\${rest#*:}; meta=\${rest%%:*}; block=\${rest#*:}
 echo CONFIG "$name"
 create_cache "$data" "$meta" "$block"
 if test "$name" = prefetch; then bench prefetch /dev/mapper/hybrid; dmsetup status hybrid; fi
 for phase in A A B B C C D D scan A A; do
  echo PHASE "$phase"
  bench "$phase" /dev/mapper/hybrid
  dmsetup status hybrid
 done
 dmsetup --noudevsync --noudevrules remove hybrid
done
dmsetup --noudevsync --noudevrules remove slow
finish
'''
# JS template escapes below are removed by Python before shell packaging.
images=[('origin.raw',128)]
for n in ('32','64','256','prefetch'): images.extend([(f'cache-{n}.raw',16),(f'meta-{n}.raw',16)])
for name,size in images:
 with (base/name).open('xb') as f: f.truncate(size<<20)
def vm(label,body,disks,crash=False):
 guest_boot=boot
 if label=='cache-absent':
  guest_boot=guest_boot.replace('test "$(cat /sys/block/vdb/size)" = 32768\n','').replace('test "$(cat /sys/block/vdc/size)" = 32768\n','')
 (root/'init').write_text(guest_boot+body.replace(chr(92)+'$','$'))
 (root/'init').chmod(0o755)
 archive=base/f'{label}.cpio'
 with archive.open('wb') as f:
  subprocess.run(['bash','-o','pipefail','-c','find . -print0 | cpio --null -o -H newc --quiet'],cwd=root,stdout=f,check=True)
 cmd=['timeout','--foreground','150','qemu-system-x86_64','-nodefaults','-no-reboot','-machine','q35,accel=kvm','-cpu','host','-m','512','-smp','2','-display','none','-serial','stdio','-monitor','none','-nic','none','-kernel',str(kernel),'-initrd',str(archive),'-append','console=ttyS0 rdinit=/init quiet loglevel=4 panic=-1']
 for idx,name in enumerate(disks):
  cmd+=['-drive',f'if=virtio,index={idx},format=raw,file={base/name},cache=none']
 print('BOOT',label,flush=True); success=False
 with (base/f'{label}.log').open('w') as log:
  # Use a separate QEMU process only for the intentionally interrupted guest.
  if crash: cmd=cmd[3:]
  p=subprocess.Popen(cmd,stdin=subprocess.DEVNULL,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,bufsize=1)
  watchdog=threading.Timer(150,p.kill) if crash else None
  if watchdog: watchdog.start()
  try:
   for line in p.stdout:
    print(line,end='',flush=True);log.write(line);log.flush()
    if line.strip()=='LAB_SUCCESS':success=True
    if crash and line.strip()=='CRASH_READY':
     p.kill();success=True;break
  finally:
   if p.poll() is None and crash and not success:p.kill()
   rc=p.wait()
   if watchdog: watchdog.cancel()
 print('BOOT_EXIT',label,rc,flush=True)
 if not success or (rc!=0 and not(crash and rc==-9)):raise SystemExit(f'Failed: {label}')
vm('adaptive',bench_script,[n for n,_ in images])
selected=['origin.raw','cache-prefetch.raw','meta-prefetch.raw']
vm('reboot','''
create_cache vdb vdc 128
bench A /dev/mapper/hybrid
dmsetup status hybrid
dmsetup --noudevsync --noudevrules remove hybrid
dmsetup --noudevsync --noudevrules remove slow
finish
''',selected)
vm('interruption','''
create_cache vdb vdc 128
bench change /dev/mapper/hybrid
bench verify /dev/mapper/hybrid
echo CRASH_READY
sleep 30
''',selected,True)
vm('crash-reopen','''
create_cache vdb vdc 128
bench verify /dev/mapper/hybrid
dmsetup status hybrid
dmsetup --noudevsync --noudevrules remove hybrid
dmsetup --noudevsync --noudevrules remove slow
bench verify /dev/vda
finish
''',selected)
vm('cache-absent','''
dmsetup --noudevsync --noudevrules remove slow
bench verify /dev/vda
finish
''',['origin.raw'])
print('SUITE_SUCCESS',base,flush=True)
