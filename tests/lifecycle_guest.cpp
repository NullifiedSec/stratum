#include "storage_session.hpp"

#include <array>
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <sys/mount.h>
#include <sys/wait.h>
#include <system_error>
#include <unistd.h>

namespace fs = std::filesystem;
using stratum::StorageSession;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void run(const char* executable, const fs::path& device) {
    const auto child = fork();
    if (child < 0) throw std::runtime_error("fork failed");
    if (child == 0) {
        execl(executable, executable, "-q", device.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
    int status;
    while (waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) throw std::runtime_error("waitpid failed");
    }
    require(WIFEXITED(status) && WEXITSTATUS(status) == 0, "Formatting failed");
}

unsigned active_loops() {
    unsigned count = 0;
    for (const auto& entry : fs::directory_iterator("/sys/block")) {
        if (entry.path().filename().string().starts_with("loop") &&
            fs::exists(entry.path() / "loop/backing_file")) ++count;
    }
    return count;
}

unsigned active_mappings() {
    unsigned count = 0;
    for (const auto& entry : fs::directory_iterator("/sys/block"))
        if (entry.path().filename().string().starts_with("dm-")) ++count;
    return count;
}

void wait_for_loops(unsigned expected) {
    for (int i = 0; i < 100; ++i) {
        if (active_loops() == expected) return;
        usleep(20000);
    }
    throw std::runtime_error("Unexpected attached loop device count");
}

class Mounted {
    bool mounted_ = false;
public:
    explicit Mounted(const fs::path& device) {
        if (mount(device.c_str(), "/game", "ext4", 0, nullptr))
            throw std::system_error(errno, std::generic_category(), "Guest filesystem mount");
        mounted_ = true;
    }
    ~Mounted() { if (mounted_) umount2("/game", 0); }
    void close() {
        if (umount2("/game", 0))
            throw std::system_error(errno, std::generic_category(), "Guest filesystem unmount");
        mounted_ = false;
    }
};

void write_test_data() {
    std::ofstream file("/game/payload", std::ios::binary);
    std::array<char, 4096> block{};
    for (std::size_t i = 0; i < block.size(); ++i) block[i] = static_cast<char>(i % 251);
    for (unsigned i = 0; i < 2048; ++i) file.write(block.data(), block.size());
    file.close();
    require(static_cast<bool>(file), "Write failed");
}

void verify_test_data() {
    std::ifstream file("/game/payload", std::ios::binary);
    std::array<char, 4096> block{};
    for (unsigned n = 0; n < 2048; ++n) {
        require(static_cast<bool>(file.read(block.data(), block.size())), "Short read");
        for (std::size_t i = 0; i < block.size(); ++i)
            require(block[i] == static_cast<char>(i % 251), "Data mismatch");
    }
    require(file.peek() == std::char_traits<char>::eof(), "Unexpected trailing data");
}

int main() {
    try {
        std::ifstream cmdline("/proc/cmdline");
        std::string args;
        std::getline(cmdline, args);
        require(geteuid() == 0 && args.find("stratum.lifecycle_test=1") != std::string::npos,
                "Only run inside the disposable lifecycle test guest");

        const fs::path origin = "/bulk/stratum-origin/origin.img";
        const fs::path cache = "/fast/stratum-cache/cache.img";
        const fs::path metadata = "/fast/stratum-cache/metadata.img";
        const auto initial = active_loops();
        const auto initial_mappings = active_mappings();
        bool rejected = false;
        try { StorageSession alias(origin, origin, metadata); }
        catch (const std::exception&) { rejected = true; }
        require(rejected, "Duplicate backing file accepted");
        wait_for_loops(initial);
        std::cout << "ALIAS_ROLLBACK_OK" << std::endl;

        // Invalid metadata size is rejected after allocating all three loops.
        rejected = false;
        try { StorageSession bad(origin, metadata, cache); }
        catch (const std::exception&) { rejected = true; }
        require(rejected, "Wrong metadata size accepted");
        wait_for_loops(initial);
        std::cout << "LOOP_ROLLBACK_OK" << std::endl;

        // An invalid superblock must fail table loading, not leave a DM device behind.
        const fs::path bad_metadata = "/bulk/corrupt-meta.img";
        {
            std::ofstream bad(bad_metadata, std::ios::binary);
            std::array<char, 4096> invalid{};
            invalid.fill(static_cast<char>(0xa5));
            bad.write(invalid.data(), invalid.size());
            bad.close();
            require(static_cast<bool>(bad), "Could not create invalid metadata fixture");
        }
        fs::resize_file(bad_metadata, 128 * 1024 * 1024);
        rejected = false;
        try { StorageSession bad(origin, cache, bad_metadata); }
        catch (const std::system_error& error) {
            rejected = std::string(error.what()).starts_with("Load cache table");
        }
        require(rejected, "Invalid metadata did not fail table load as expected");
        wait_for_loops(initial);
        require(active_mappings() == initial_mappings, "Mapping leaked on table load failure");
        std::cout << "TABLE_ROLLBACK_OK" << std::endl;

        {
            StorageSession volume(origin, cache, metadata);
            require(active_loops() == initial + 3, "Expected three attached loops");
            run("/usr/bin/mkfs.ext4", volume.device());
            Mounted mount(volume.device());
            write_test_data();
            verify_test_data();

            rejected = false;
            try { volume.close(); }
            catch (const std::system_error& error) { rejected = error.code().value() == EBUSY; }
            require(rejected, "Busy mapping removal was not refused");
            verify_test_data();
            require(active_loops() == initial + 3, "Busy close released backing devices");
            std::cout << "BUSY_CLOSE_OK" << std::endl;
            mount.close();
            volume.close();
            volume.close();
        }
        wait_for_loops(initial);
        std::cout << "CLEAN_CLOSE_OK" << std::endl;

        {
            StorageSession reopened(origin, cache, metadata);
            Mounted mount(reopened.device());
            verify_test_data();
            mount.close();
            reopened.close();
        }
        wait_for_loops(initial);
        require(active_mappings() == initial_mappings, "Mapping leaked after close");
        std::cout << "REOPEN_OK" << std::endl;
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Lifecycle test failed: " << e.what() << '\n';
        return 1;
    }
}
