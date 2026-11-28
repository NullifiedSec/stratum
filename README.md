# Stratum

Experimental hybrid storage for Linux using dm-cache.

The idea is to use a small amount of SSD space to accelerate a much larger HDD volume without repartitioning either drive. Stratum uses the existing Linux device mapper to cache frequently accessed blocks across file-backed storage devices.

> [!WARNING]
> Stratum is currently a research prototype, not a finished storage utility. The experiments run inside isolated QEMU guests. Native deployment has not been tested. Do not use it with important data.

## How it works

- An origin image on bulk storage holds the actual data.
- Separate cache and metadata images reside on fast storage.
- Direct I/O loop devices expose the images as block devices.
- dm-cache uses SMQ to manage block promotion and eviction.
- Writethrough mode keeps writes on the origin as well.
- An ext4 filesystem sits on top of the resulting logical volume.

The filesystem experiment uses ext4 for the origin backing filesystem and Btrfs with NOCOW for the cache files. No physical partitions are passed through to the guest.

## Experiment results

| Experiment | Result |
| --- | --- |
| Basic caching | 256 reads in 9.56 ms with a warm cache vs 2.724 s without caching |
| Cache capacity | 74.95% hit rate and 3.44x faster completion with a 256 MiB cache |
| Block size | Tested 32, 64 and 256 KiB blocks |
| Sequential prefetch | No net performance improvement |
| Guest restart | 2,048 cache hits with zero misses after restart |
| Interrupted guest | Flushed test write survived forced termination and reopening |
| Cache removal | Origin remained readable and all 128 MiB matched the expected data |
| File-backed filesystem | Direct I/O enabled, e2fsck passed and recovered file hash matched |
| Cache eviction | 256 demotions and 512 total promotions |

The raw guest logs are available in [results](results/).

These are synthetic benchmarks from individual runs. Both storage tiers are backed by NVMe and HDD latency is simulated using dm-delay. Actual HDD and gaming performance has not been measured. The interruption test was performed after a flushed write, not during a hardware power failure.

## Running the experiments

The experiments were tested on an Arch-based Linux system running kernel 7.2.5-1-cachyos. Other distributions have not been tested.

Requirements:

- QEMU/KVM with access to /dev/kvm
- Matching kernel image and modules
- initcpio BusyBox
- Python 3 and GCC
- cpio, zstd, kmod and device-mapper
- ext4 and Btrfs utilities for the filesystem experiment

Run from the repository root as a regular user, not root. Each experiment creates a new private lab directory in your home directory using disposable backing files.

```sh
python3 experiments/basic_cache.py
python3 experiments/cache_capacity.py
python3 experiments/block_size_and_recovery.py
python3 experiments/migration_and_eviction.py
python3 experiments/file_backed_filesystem.py
```

## Validation

```sh
./scripts/validate.sh
```

This checks Python syntax, compiles the C benchmarks and verifies the archived experiment results. It does not run the VM experiments. The GitHub Actions workflow runs the same checks and is manually triggered.

## Reference

[Linux dm-cache documentation](https://docs.kernel.org/admin-guide/device-mapper/cache.html)
