# Installation

Stratum 0.1.0-alpha.1 targets Linux only. Build from source on the target machine with CMake 3.20+, a C++20 compiler and Linux kernel headers. Python 3 is needed for tests.

The default build permits read-only planning on a normal host. Native lifecycle is explicitly opt-in and requires a trusted root administrator. See the [native pilot guide](native-pilot.md) before enabling it.

## Build and stage

```sh
cmake -S . -B build/cli -DCMAKE_BUILD_TYPE=Release
cmake --build build/cli
ctest --test-dir build/cli --output-on-failure
cmake --install build/cli --prefix "$PWD/build/stage"
./build/stage/bin/stratum --version
```

The staged binary is ready for ordinary-user planning. No system files have been installed.

To enable the native pilot, build in a separate directory:

```sh
cmake -S . -B build/native -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTING=OFF -DSTRATUM_ENABLE_NATIVE_PILOT=ON
cmake --build build/native
cmake --install build/native --prefix "$PWD/build/native-stage"
./build/native-stage/bin/stratum --version
```

## System installation

Review and trust the binary before running it as root. For a new installation only, check that `/usr/local/bin/stratum` does not already exist (including as a symlink).

```sh
sudo install -o root -g root -m 0755 build/native-stage/bin/stratum /usr/local/bin/stratum
stratum --version
```

Use the default staged binary instead if you only need planning. Never grant setuid or file capabilities. No background daemon, automatic mounts or boot-time changes are installed.

## Uninstallation

Close all managed volumes first. Remove only the executable installed by these instructions:

```sh
sudo rm /usr/local/bin/stratum
```

This does not delete storage images, configuration or user data. Keep both backing tiers and the corresponding volume configuration if you intend to reopen the volume later. Never delete a backing file while active.

## Compatibility

The native pilot has been tested on one Arch-based x86-64 Linux system. A working loop driver with LOOP_CONFIGURE/direct I/O, device-mapper cache and SMQ support, ext4 and compatible backing filesystems are required. The formatter must be a trusted regular executable at /usr/bin/mkfs.ext4. Other distributions and kernel versions remain unverified. No prebuilt cross-distribution binary is provided.
