# Stratum

Experimental file-backed hybrid storage for Linux.

Stratum investigates using a small fast storage tier to accelerate a larger slow storage tier through Linux device-mapper caching. It is independent of MahoOS and does not implement a custom kernel cache.

**Status: research prototype. Not ready for installation on real data.** There is no native deployment CLI yet.

## Architecture

- Origin image on bulk storage (ext4 in the filesystem experiment).
- Preallocated cache and metadata images on fast storage (Btrfs NOCOW in the experiment).
- Direct-I/O loop devices feeding Linux dm-cache with SMQ and writethrough.
- An ext4 filesystem on the resulting logical volume.

The experiments use isolated QEMU/KVM guests, with disposable regular files as virtual disks. The host's physical partitions are not passed to QEMU. The scripts are intended for a normal unprivileged Linux user.

## Evidence

| Experiment | Result |
| --- | --- |
| Basic caching | Warm pass 256 reads in 9.56 ms vs 2.724 s simulated uncached |
| Capacity pressure | 256 MiB cache: 74.95% final-pass hit rate, 3.44x completion speedup |
| Block sizes | 32, 64, 256 KiB compared |
| Sequential prefetch | No net benefit shown |
| Guest restart | 2,048 subsequent cache hits, zero misses |
| Interrupted guest | Flushed test write verified after guest termination and reopen |
| Cache absent | Origin read succeeded; separate host-side read verified all 128 MiB |
| File-backed filesystem | Direct I/O, clean e2fsck, matching recovered file SHA-256 |
| Aging | 256 demotions and 512 total promotions across the run |

See [results](results/) for guest logs. These are single-run synthetic results, not physical HDD or gaming measurements. Both tiers reside on NVMe; slow I/O is modeled with dm-delay. A forced VM termination after a flushed write is not equivalent to a hardware power failure.

## Reproducing the experiments

The original harnesses are retained in [experiments](experiments/), including their historical filenames. Review source before execution. They depend on the running Arch-family kernel image and modules, initcpio BusyBox, QEMU/KVM, Python 3, GCC, cpio, zstd, kmod, device-mapper and (for the filesystem experiment) ext4/Btrfs utilities. Each run creates a new private lab directory under the user's home directory. Do not run as root.

From the repository root:

```sh
python3 experiments/maho-tier-lab.py
python3 experiments/maho-tier-pressure.py
python3 experiments/maho-tier-adaptive.py
python3 experiments/maho-tier-aging.py
python3 experiments/maho-tier-filesystem.py
```

The harnesses are research code, not a general-purpose installer. They have been run on a single Arch-family host (kernel 7.2.5-1-cachyos). Compatibility with other distributions is not established.

## Next milestone

A standalone native CLI with explicit validation, exclusive file creation, safe lifecycle handling, cache telemetry, and a documented recovery path. Before deployment: fault injection, filesystem-level recovery tests, a disposable native pilot, then actual HDD/SSD workload measurements with the owner's consent.

No automatic activation, writeback caching, repartitioning, or migration of existing user data is part of the initial scope.

Reference: [Linux dm-cache documentation](https://docs.kernel.org/admin-guide/device-mapper/cache.html).
