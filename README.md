# Stratum

Experimental hybrid storage for Linux using dm-cache.

The idea is to use a small amount of SSD space to accelerate a much larger HDD volume without repartitioning either drive. Stratum uses the existing Linux device mapper to cache frequently accessed blocks across file-backed storage devices.

> [!WARNING]
> Stratum is currently a research prototype. The default build permits only read-only planning on the host. An opt-in native pilot build has passed guest tests but has not been validated on a live host. Do not use it with important data.

## CLI

Build with a C++20 compiler, CMake and Python 3:

```sh
cmake -S . -B build/cli -DCMAKE_BUILD_TYPE=Release
cmake --build build/cli
./build/cli/stratum plan /mnt/media ~/cache 200G 20G
```

The two directories must already exist. The sizes are the origin and cache capacities. M and G represent MiB and GiB.

The plan checks available space, backing filesystem types, directory access, required tools and detected kernel support. It includes a 128 MiB metadata allowance, a 1 GiB reserve per filesystem and a provisional 32 GiB cache limit. These are prototype planning constraints, not validated deployment limits.

Planning does not allocate files, load modules or create storage mappings. Different filesystems alone do not prove that the paths are on different physical devices.

The complete lifecycle can be exercised inside the disposable test guest:

```sh
stratum create /bulk /fast 128M 16M
stratum status /bulk/stratum-origin
stratum close /bulk/stratum-origin
stratum open /bulk/stratum-origin
```

Create allocates new backing files, initializes dm-cache, formats a new ext4 filesystem and mounts it at `/bulk/stratum-origin/data`. It refuses existing volume directories. Open never formats a volume. Status reports the cache utilization, read and write counters, hit rate, dirty blocks and mount state. Close refuses busy filesystems and unrelated mounts.

The lifecycle commands require root-owned storage paths with no group or world writable ancestors. The default build restricts these operations to the test guest. The current configuration format for complete volumes is version 3. An interrupted initialization can leave partial files behind and requires manual investigation. Do not manually attach those files as a volume.

## Native pilot build

Build the separate experimental executable as a normal user:

```sh
cmake -S . -B build/native -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DSTRATUM_ENABLE_NATIVE_PILOT=ON
cmake --build build/native
```

Native lifecycle commands require an administrator with real and effective UID 0. Do not install this executable as setuid or grant it file capabilities. The intended pilot uses existing, separately mounted ext4 or Btrfs backing filesystems under root-owned, non-writable paths and requires the loop, dm_cache and dm_cache_smq modules to be loaded. Both paths must allow the intended user to traverse to the data directory.

The optional `--owner UID:GID` argument sets the initial ext4 root directory ownership to a nonzero numeric user and group ID. The backing files and configuration remain root-owned. The mounted data directory is private to the designated user by default. This requires a formatter supporting the root_owner and root_perms extended options.

Only disposable pilot data should be used. Native operation has not yet been tested outside QEMU.

## How it works

- An origin image on bulk storage holds the actual data.
- Separate cache and metadata images reside on fast storage.
- Direct I/O loop devices expose the images as block devices.
- dm-cache uses SMQ to manage block promotion and eviction.
- Writethrough mode keeps writes on the origin as well.
- Discard passdown is disabled to preserve preallocated origin space.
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
| CLI provisioning | Exclusive allocation, collision rollback and matching recovered file hash |
| C++ storage lifecycle | Direct kernel loop and device-mapper ioctls, busy-close rejection, invalid metadata rollback and verified reopening |
| Cross-process lifecycle | Duplicate open protection, backing file identity checks, clean close and verified reopening |
| Complete CLI | Initial format, automatic mounting, cache statistics, refusal of unsafe paths and foreign mounts, preserved file hash |
| Capacity reservation | Allocated origin blocks retained after formatting and trimming |
| CLI fault injection | Seven guest boots, three forced terminations, allocation rollback, filesystem ENOSPC, missing cache, sparse backing file and corrupt metadata rejection |
| Physical USB and NVMe | 73.3x faster median warm-cache random reads, 100% hits across four warm passes; full-volume scan 4.3% slower than bare USB |
| Physical cache pressure | 1.18x overall read throughput, 3.56x faster original-region revisit, 26.48% cumulative hit rate, no evictions during the short run; all writes and the full origin verified |
| Native pilot permissions | Opt-in binary tested without guest boot flag; authorized application user can write while backing files and administrative commands remain restricted |

The raw guest logs are available in [results](results/).

The earlier performance experiments use NVMe-backed virtual disks and simulated HDD latency. The physical USB experiment uses a SanDisk Cruzer Blade connected at USB 2.0 and an internal NVMe SSD, with regular backing files and no simulated delay. Actual HDD and gaming performance has not been measured. The CLI fault tests also interrupt initialization and an unsynced workload. Previously committed data is checked after reopening. The tests do not guarantee persistence of unsynced writes or simulate physical drive power loss. Origin-only recovery was tested with the cache disk absent, using a read-only filesystem check and mount. There is no automatic cache-loss recovery command.

## Running the experiments

The experiments were tested on an Arch-based Linux system running kernel 7.2.5-1-cachyos. Other distributions have not been tested.

Requirements:

- QEMU/KVM with access to /dev/kvm
- Matching kernel image and modules
- initcpio BusyBox
- Python 3 and GCC
- cpio, zstd, kmod and device-mapper
- ext4 and Btrfs utilities for the filesystem experiment
- getfattr and setfattr for the complete CLI experiment

Run from the repository root as a regular user, not root. Each experiment creates a new private lab directory in your home directory using disposable backing files.

```sh
python3 experiments/basic_cache.py
python3 experiments/cache_capacity.py
python3 experiments/block_size_and_recovery.py
python3 experiments/migration_and_eviction.py
python3 experiments/file_backed_filesystem.py
python3 experiments/cli_provisioning.py  # Requires the built CLI
python3 experiments/cli_lifecycle.py    # Requires the built test binaries
python3 experiments/cli_cross_process.py # Requires the built CLI
python3 experiments/cli_complete.py      # Requires the built CLI
python3 experiments/cli_faults.py        # Requires the built CLI
python3 experiments/cli_native_permissions.py # Requires default and native pilot builds
```

For the physical USB experiment, provide an existing writable directory on a mounted removable USB filesystem:

```sh
python3 experiments/physical_tiers.py /path/to/usb
```

This creates a new 128 MiB test image on the USB and separate cache, metadata and reference images on the host filesystem. It does not format or pass through a physical drive. The measured working set is 8 MiB with a 32 MiB cache. Results are specific to this workload and are not an HDD or game benchmark.

```sh
python3 experiments/physical_pressure.py /path/to/usb
```

The pressure experiment uses a 256 MiB origin and 32 MiB cache, with 70% localized requests in shifting 16 MiB regions and 30% requests distributed across the origin. It compares seven identical passes on USB, NVMe and the hybrid device, then writes 128 distinct 4 KiB blocks and verifies the entire origin before and after removing the mapping. This is a short test, not proof of sustained eviction performance.

## Validation

```sh
./scripts/validate.sh
```

This builds and tests the C++ CLI, checks Python syntax, compiles the C benchmarks and verifies the archived experiment results. It does not run the VM experiments. The GitHub Actions workflow runs the same checks and is manually triggered.

## Reference

[Linux dm-cache documentation](https://docs.kernel.org/admin-guide/device-mapper/cache.html)
