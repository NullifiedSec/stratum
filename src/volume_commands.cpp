#include "volume_commands.hpp"
#include "storage_session.hpp"

#include <array>
#include <cerrno>
#include <charconv>
#include <filesystem>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <system_error>
#include <unistd.h>

namespace {
namespace fs = std::filesystem;

class LockedFile {
    int fd_;
public:
    explicit LockedFile(const fs::path& path)
        : fd_(open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)) {
        if (fd_ < 0) throw std::system_error(errno, std::generic_category(), "Open volume configuration");
        struct stat st {};
        if (fstat(fd_, &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1 ||
            st.st_uid != 0 || (st.st_mode & 077) || st.st_size <= 0 || st.st_size > 8192 ||
            flock(fd_, LOCK_EX | LOCK_NB)) {
            close(fd_);
            throw std::runtime_error("Invalid or busy volume configuration");
        }
    }
    ~LockedFile() { close(fd_); }
    LockedFile(const LockedFile&) = delete;
    LockedFile& operator=(const LockedFile&) = delete;
    std::string read_all() const {
        std::array<char, 8193> buf{};
        std::string result;
        for (;;) {
            const auto n = read(fd_, buf.data(), buf.size());
            if (n < 0 && errno == EINTR) continue;
            if (n < 0) throw std::system_error(errno, std::generic_category(), "Read volume configuration");
            if (!n) return result;
            result.append(buf.data(), static_cast<std::size_t>(n));
            if (result.size() > 8192) throw std::runtime_error("Volume configuration too large");
        }
    }
};

bool guest_enabled() {
    if (geteuid() != 0) return false;
    std::ifstream input("/proc/cmdline");
    std::string token;
    while (input >> token) if (token == "stratum.lifecycle_test=1") return true;
    return false;
}

std::uint64_t size_value(const std::string& input) {
    std::uint64_t n{};
    const auto r = std::from_chars(input.data(), input.data() + input.size(), n);
    if (r.ec != std::errc{} || r.ptr != input.data() + input.size() || !n)
        throw std::runtime_error("Invalid configured size");
    return n;
}

void check_directory(const fs::path& path) {
    struct stat st {};
    if (lstat(path.c_str(), &st) || !S_ISDIR(st.st_mode) || st.st_uid != 0 ||
        (st.st_mode & 077) || fs::canonical(path) != path)
        throw std::runtime_error("Expected a private, root-owned volume directory");
}

void check_file(const fs::path& path, std::uint64_t expected_size, const std::string& id) {
    struct stat st {};
    if (lstat(path.c_str(), &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1 ||
        st.st_uid != 0 || (st.st_mode & 077) || st.st_size <= 0 ||
        static_cast<std::uint64_t>(st.st_size) != expected_size)
        throw std::runtime_error("Backing file missing, unsafe or incorrectly sized: " + path.string());
    const auto expected = id + ":" + path.filename().string();
    std::array<char, 128> actual{};
    const auto n = lgetxattr(path.c_str(), "user.stratum.identity", actual.data(), actual.size());
    if (n < 0 || std::string_view(actual.data(), static_cast<std::size_t>(n)) != expected)
        throw std::runtime_error("Backing file volume identity mismatch: " + path.string());
}
}

int volume_command(std::string_view command, const char* directory) {
    // Explicitly gated until privileged path traversal and crash recovery are hardened.
    if (!guest_enabled())
        throw std::runtime_error("Volume lifecycle is currently available only in the isolated test guest");
    const auto dir = fs::canonical(directory);
    if (dir.filename() != "stratum-origin") throw std::runtime_error("Expected a stratum-origin directory");
    check_directory(dir);
    LockedFile lock(dir / "volume.conf");
    std::istringstream stream(lock.read_all());
    std::map<std::string, std::string> values;
    std::string line;
    while (std::getline(stream, line)) {
        const auto split = line.find('=');
        if (split == std::string::npos || split == 0 ||
            !values.emplace(line.substr(0, split), line.substr(split + 1)).second)
            throw std::runtime_error("Invalid or duplicate configuration field");
    }
    if (values.size() != 7 || values.at("version") != "2" || values.at("state") != "prepared")
        throw std::runtime_error("Unsupported volume configuration");
    const auto& id = values.at("id");
    const fs::path fast(values.at("cache_directory"));
    if (!fast.is_absolute() || fast.filename() != "stratum-cache")
        throw std::runtime_error("Invalid cache directory");
    check_directory(fast);
    const auto origin = dir / "origin.img", cache = fast / "cache.img", meta = fast / "metadata.img";
    check_file(origin, size_value(values.at("origin_bytes")), id);
    check_file(cache, size_value(values.at("cache_bytes")), id);
    check_file(meta, size_value(values.at("metadata_bytes")), id);
    const auto status = stratum::StorageSession::status(origin, cache, meta, id, command == "close");
    if (command != "open" || status != "Closed") {
        std::cout << status << '\n';
        return 0;
    }
    stratum::StorageSession session(origin, cache, meta, id);
    const auto device = session.device().string();
    session.persist();
    std::cout << "Open: " << device << '\n';
    return 0;
}
