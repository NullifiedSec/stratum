#include "provision.hpp"
#include <algorithm>
#include <array>
#include <sys/random.h>
#include <cerrno>
#include <fcntl.h>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <system_error>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <sys/xattr.h>
#include <unistd.h>
#include <linux/fs.h>
#include <linux/magic.h>
#include <utility>

namespace {
using Bytes = std::uint64_t;
constexpr Bytes MiB = 1024 * 1024;
constexpr Bytes GiB = 1024 * MiB;
constexpr Bytes metadata = 128 * MiB;
constexpr Bytes reserve = GiB;

[[noreturn]] void fail(const std::string& operation, int code = errno) {
    throw std::system_error(code, std::generic_category(), operation);
}

class Fd {
    int fd_;
public:
    explicit Fd(int fd) : fd_(fd) { if (fd < 0) fail("open"); }
    ~Fd() { if (fd_ >= 0) ::close(fd_); }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    Fd(Fd&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
    int get() const { return fd_; }
};

std::string volume_id() {
    std::array<unsigned char, 16> bytes{};
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const auto n = getrandom(bytes.data() + offset, bytes.size() - offset, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) fail("Generate volume ID", n == 0 ? EIO : errno);
        offset += static_cast<std::size_t>(n);
    }
    constexpr char hex[] = "0123456789abcdef";
    std::string id;
    for (auto byte : bytes) { id += hex[byte >> 4]; id += hex[byte & 15]; }
    return id;
}

void sync_fd(int fd) {
    if (fsync(fd)) fail("fsync");
}

struct Parent {
    Fd fd;
    struct statfs fs {};
    struct statvfs usage {};
    explicit Parent(const std::filesystem::path& path)
        : fd(open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)) {
        if (fstatfs(fd.get(), &fs) || fstatvfs(fd.get(), &usage)) fail("inspect backing directory");
        if (fs.f_type != EXT4_SUPER_MAGIC && fs.f_type != BTRFS_SUPER_MAGIC)
            throw std::runtime_error("Unsupported backing filesystem");
        if (usage.f_flag & ST_RDONLY) throw std::runtime_error("Backing filesystem is read only");
    }
    Bytes available() const {
        if (!usage.f_frsize || usage.f_bavail > std::numeric_limits<Bytes>::max() / usage.f_frsize)
            throw std::runtime_error("Invalid filesystem capacity");
        return usage.f_bavail * usage.f_frsize;
    }
};

bool same_fs(const Parent& a, const Parent& b) {
    return a.fs.f_type == b.fs.f_type &&
        a.fs.f_fsid.__val[0] == b.fs.f_fsid.__val[0] &&
        a.fs.f_fsid.__val[1] == b.fs.f_fsid.__val[1];
}

Bytes add(Bytes a, Bytes b) {
    if (b > std::numeric_limits<Bytes>::max() - a) throw std::runtime_error("Capacity overflow");
    return a + b;
}

// A private, newly created directory. Rollback only touches names we created.
class VolumeDir {
    int parent_;
    const char* name_;
    Fd fd_;
    bool keep_ = false;
    bool created_[3] = {};
    static constexpr const char* files_[] = {"origin.img", "cache.img", "metadata.img"};
    bool manifest_ = false;
    bool data_ = false;

    static Fd make(int parent, const char* name) {
        if (mkdirat(parent, name, 0700)) fail(std::string("Create directory ") + name);
        int fd = openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0) {
            int saved = errno;
            unlinkat(parent, name, AT_REMOVEDIR);
            fail("Open new directory", saved);
        }
        return Fd(fd);
    }
public:
    VolumeDir(int parent, const char* name) : parent_(parent), name_(name), fd_(make(parent, name)) {}
    VolumeDir(const VolumeDir&) = delete;
    VolumeDir& operator=(const VolumeDir&) = delete;
    ~VolumeDir() {
        if (keep_) return;
        bool failed = false;
        if (manifest_ && unlinkat(fd_.get(), "volume.conf", 0)) failed = true;
        if (data_ && unlinkat(fd_.get(), "data", AT_REMOVEDIR)) failed = true;
        for (unsigned i = 0; i < 3; ++i)
            if (created_[i] && unlinkat(fd_.get(), files_[i], 0)) failed = true;
        if (unlinkat(parent_, name_, AT_REMOVEDIR)) failed = true;
        if (failed) std::cerr << "Rollback incomplete for " << name_ << "; inspect manually.\n";
    }
    void allocate(unsigned index, Bytes bytes, bool nocow, const std::string& id) {
        int raw = openat(fd_.get(), files_[index], O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (raw < 0) fail(std::string("Create ") + files_[index]);
        Fd file(raw);
        created_[index] = true;
        const auto identity = id + ":" + files_[index];
        if (fsetxattr(file.get(), "user.stratum.identity", identity.data(), identity.size(), XATTR_CREATE))
            fail("Bind backing file to volume identity");
        if (nocow) {
            long flags = 0;
            if (ioctl(file.get(), FS_IOC_GETFLAGS, &flags)) fail("Read Btrfs file flags");
            flags |= FS_NOCOW_FL;
            if (ioctl(file.get(), FS_IOC_SETFLAGS, &flags)) fail("Set Btrfs NOCOW");
            flags = 0;
            if (ioctl(file.get(), FS_IOC_GETFLAGS, &flags) || !(flags & FS_NOCOW_FL))
                throw std::runtime_error("Btrfs NOCOW verification failed");
        }
        if (bytes > static_cast<Bytes>(std::numeric_limits<off_t>::max()))
            throw std::runtime_error("File too large");
        const int rc = posix_fallocate(file.get(), 0, static_cast<off_t>(bytes));
        if (rc) fail(std::string("Allocate ") + files_[index], rc);
        struct stat st {};
        if (fstat(file.get(), &st)) fail("Verify backing file");
        if (!S_ISREG(st.st_mode) || static_cast<Bytes>(st.st_size) != bytes)
            throw std::runtime_error("Backing file size mismatch");
        sync_fd(file.get());
    }
    void data_directory() {
        if (mkdirat(fd_.get(), "data", 0700)) fail("Create data directory");
        data_ = true;
        // Users may traverse to the mounted data, not list or modify backing files.
        if (fchmod(fd_.get(), 0711)) fail("Set volume traversal permissions");
    }
    void manifest(const std::string& data) {
        int raw = openat(fd_.get(), "volume.conf", O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (raw < 0) fail("Create volume configuration");
        Fd file(raw);
        manifest_ = true;
        std::size_t offset = 0;
        while (offset < data.size()) {
            auto n = write(file.get(), data.data() + offset, data.size() - offset);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) fail("Write volume configuration", n == 0 ? EIO : errno);
            offset += static_cast<std::size_t>(n);
        }
        sync_fd(file.get());
    }
    void sync() { sync_fd(fd_.get()); sync_fd(parent_); }
    void commit() noexcept { keep_ = true; }
};
}

void provision(const std::filesystem::path& origin, const std::filesystem::path& cache,
               Bytes origin_size, Bytes cache_size, bool filesystem) {
    if (cache_size == 0 || origin_size <= cache_size || cache_size > 32 * GiB ||
        origin_size > static_cast<Bytes>(std::numeric_limits<off_t>::max()))
        throw std::runtime_error("Invalid provisioning sizes");
    Parent slow(origin), fast(cache);
    const auto fast_required = add(add(cache_size, metadata), reserve);
    if (same_fs(slow, fast)) {
        if (add(add(origin_size, cache_size), add(metadata, reserve)) > std::min(slow.available(), fast.available()))
            throw std::runtime_error("Insufficient combined free space");
    } else if (add(origin_size, reserve) > slow.available() || fast_required > fast.available()) {
        throw std::runtime_error("Insufficient free space");
    }

    VolumeDir origin_dir(slow.fd.get(), "stratum-origin");
    VolumeDir cache_dir(fast.fd.get(), "stratum-cache");
    const auto id = volume_id();
    origin_dir.allocate(0, origin_size, slow.fs.f_type == BTRFS_SUPER_MAGIC, id);
    cache_dir.allocate(1, cache_size, fast.fs.f_type == BTRFS_SUPER_MAGIC, id);
    cache_dir.allocate(2, metadata, fast.fs.f_type == BTRFS_SUPER_MAGIC, id);
    cache_dir.sync();
    if (filesystem) origin_dir.data_directory();
    origin_dir.manifest(std::string(filesystem ? "version=3\n" : "version=2\n") + "state=prepared\nid=" + id +
        "\norigin_bytes=" + std::to_string(origin_size) +
        "\ncache_bytes=" + std::to_string(cache_size) + "\nmetadata_bytes=" + std::to_string(metadata) +
        "\ncache_directory=" + (cache / "stratum-cache").string() + "\n");
    origin_dir.sync();
    cache_dir.commit();
    origin_dir.commit();
    std::cout << "Prepared: " << (origin / "stratum-origin").string()
              << "\nCache: " << (cache / "stratum-cache").string()
              << "\nBacking files allocated. Volume is not formatted or activated.\n";
}
