# Stratum

Experimental hybrid storage for Linux using dm-cache.

The idea is to use a small amount of SSD space to accelerate a much larger HDD volume without repartitioning either drive. Stratum uses the existing Linux device mapper to cache frequently accessed blocks across file-backed storage devices.

> [!WARNING]
> Stratum is currently a research prototype. The native CLI can plan storage layouts and allocate backing files. Opening and closing volumes is restricted to the isolated test guest. Do not use it with important data.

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

To allocate new backing files with the same layout:

```sh
./build/cli/stratum create /mnt/media ~/cache 200G 20G
```

This allocates the requested space in new `stratum-origin` and `stratum-cache` directories. It refuses existing directories, sets NOCOW on Btrfs backing files before allocation and saves the layout in `volume.conf`. It does not format the files or attach any loop devices.

Provisioning has been tested inside QEMU with disposable ext4 and Btrfs disks. An interrupted process can leave partial files behind. Do not manually attach them as a volume.

The lifecycle experiment uses three additional commands inside the test guest:

```sh
stratum open /bulk/stratum-origin
stratum status /bulk/stratum-origin
stratum close /bulk/stratum-origin
```

The commands verify the volume configuration, backing file identities and live mapping. Closing refuses a busy mapping. Opening does not format the volume. Existing version 1 configurations are not supported by the lifecycle commands.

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
| CLI provisioning | Exclusive allocation, collision rollback and matching recovered file hash |
| C++ storage lifecycle | Direct kernel loop and device-mapper ioctls, busy-close rejection, invalid metadata rollback and verified reopening |
| Cross-process lifecycle | Duplicate open protection, backing file identity checks, clean close and verified reopening |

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
python3 experiments/cli_provisioning.py  # Requires the built CLI
python3 experiments/cli_lifecycle.py    # Requires the built test binaries
python3 experiments/cli_cross_process.py # Requires the built CLI
```

## Validation

```sh
./scripts/validate.sh
```

This builds and tests the C++ CLI, checks Python syntax, compiles the C benchmarks and verifies the archived experiment results. It does not run the VM experiments. The GitHub Actions workflow runs the same checks and is manually triggered.

## Reference

[Linux dm-cache documentation](https://docs.kernel.org/admin-guide/device-mapper/cache.html)
