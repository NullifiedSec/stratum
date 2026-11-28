#include "storage_session.hpp"

#include <array>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <linux/dm-ioctl.h>
#include <linux/fs.h>
#include <linux/loop.h>
#include <stdexcept>
#include <string>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <system_error>
#include <unistd.h>
#include <utility>

namespace stratum {
namespace {
constexpr std::uint64_t cache_block = 256 * 1024;
constexpr std::uint64_t metadata_size = 128 * 1024 * 1024;

[[noreturn]] void fail(const char* what, int code = errno) {
    throw std::system_error(code, std::generic_category(), what);
}

class Fd {
    int fd_ = -1;
public:
    Fd() = default;
    explicit Fd(int fd) : fd_(fd) { if (fd < 0) fail("open"); }
    ~Fd() { reset(); }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    Fd(Fd&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
    Fd& operator=(Fd&& other) noexcept {
        if (this != &other) { reset(); fd_ = std::exchange(other.fd_, -1); }
        return *this;
    }
    void reset() noexcept { if (fd_ >= 0) { ::close(fd_); fd_ = -1; } }
    int get() const { return fd_; }
};

class Loop {
    Fd backing_;
    Fd device_;
    dev_t dev_{};
    std::uint64_t size_{};
public:
    explicit Loop(const std::filesystem::path& path)
        : backing_(::open(path.c_str(), O_RDWR | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK)) {
        struct stat st {};
        if (fstat(backing_.get(), &st)) fail("Inspect backing file");
        if (!S_ISREG(st.st_mode) || st.st_nlink != 1 || st.st_size <= 0 ||
            st.st_size % cache_block != 0)
            throw std::runtime_error("Expected a single-link, aligned regular backing file");
        size_ = static_cast<std::uint64_t>(st.st_size);
        if (flock(backing_.get(), LOCK_EX | LOCK_NB)) fail("Lock backing file");
        Fd control(::open("/dev/loop-control", O_RDWR | O_CLOEXEC | O_NOFOLLOW));
        struct stat ctl {};
        if (fstat(control.get(), &ctl) || !S_ISCHR(ctl.st_mode) ||
            major(ctl.st_rdev) != 10 || minor(ctl.st_rdev) != 237)
            throw std::runtime_error("Invalid loop control device");
        for (unsigned attempt = 0; attempt < 32; ++attempt) {
            const int number = ioctl(control.get(), LOOP_CTL_GET_FREE);
            if (number < 0) fail("Find loop device");
            const auto node = "/dev/loop" + std::to_string(number);
            Fd candidate(::open(node.c_str(), O_RDWR | O_CLOEXEC | O_NOFOLLOW));
            struct stat loop {};
            if (fstat(candidate.get(), &loop) || !S_ISBLK(loop.st_mode) ||
                major(loop.st_rdev) != 7 || minor(loop.st_rdev) != static_cast<unsigned>(number))
                throw std::runtime_error("Invalid loop device node");
            struct loop_config config {};
            config.fd = static_cast<std::uint32_t>(backing_.get());
            config.info.lo_flags = LO_FLAGS_AUTOCLEAR | LO_FLAGS_DIRECT_IO;
            if (ioctl(candidate.get(), LOOP_CONFIGURE, &config)) {
                if (errno == EBUSY) continue;
                fail("Configure loop device");
            }
            // Hold the device open; autoclear detaches it after its last user closes.
            device_ = std::move(candidate);
            struct loop_info64 actual {};
            std::uint64_t length{};
            if (ioctl(device_.get(), LOOP_GET_STATUS64, &actual) ||
                ioctl(device_.get(), BLKGETSIZE64, &length)) fail("Verify loop device");
            if (!(actual.lo_flags & LO_FLAGS_AUTOCLEAR) || !(actual.lo_flags & LO_FLAGS_DIRECT_IO) ||
                actual.lo_flags & LO_FLAGS_READ_ONLY ||
                actual.lo_inode != st.st_ino || actual.lo_device != st.st_dev ||
                actual.lo_offset || length != size_)
                throw std::runtime_error("Loop identity, size or direct I/O verification failed");
            dev_ = loop.st_rdev;
            return;
        }
        throw std::runtime_error("No uncontested loop device available");
    }
    std::uint64_t size() const { return size_; }
    std::string id() const { return std::to_string(major(dev_)) + ":" + std::to_string(minor(dev_)); }
};

std::string random_id() {
    std::array<unsigned char, 16> bytes{};
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const auto n = getrandom(bytes.data() + offset, bytes.size() - offset, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) fail("Generate mapping ID", n == 0 ? EIO : errno);
        offset += static_cast<std::size_t>(n);
    }
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    for (auto b : bytes) { result += hex[b >> 4]; result += hex[b & 15]; }
    return result;
}

struct alignas(8) DmBuffer {
    std::array<unsigned char, 4096> bytes{};
    dm_ioctl* header() { return reinterpret_cast<dm_ioctl*>(bytes.data()); }
    explicit DmBuffer(const std::string& uuid, const std::string& name = "") {
        auto* h = header();
        h->version[0] = DM_VERSION_MAJOR;
        h->version[1] = 0;
        h->version[2] = 0;
        h->data_size = bytes.size();
        h->data_start = sizeof(dm_ioctl);
        if (uuid.size() >= sizeof(h->uuid) || name.size() >= sizeof(h->name))
            throw std::runtime_error("Mapping identifier too long");
        std::memcpy(h->uuid, uuid.data(), uuid.size());
        std::memcpy(h->name, name.data(), name.size());
    }
};

class Mapping {
    Fd control_;
    std::string id_;
    std::string name_;
    bool owned_ = false;
    dev_t dev_{};

    void request(unsigned long op, DmBuffer& buffer, const char* operation) {
        if (ioctl(control_.get(), op, buffer.header())) fail(operation);
    }
public:
    Mapping(const Loop& origin, const Loop& cache, const Loop& meta)
        : control_(::open("/dev/mapper/control", O_RDWR | O_NOFOLLOW | O_CLOEXEC)),
          id_("STRATUM-" + random_id()), name_("stratum-" + id_.substr(8)) {
        struct stat ctl {};
        if (fstat(control_.get(), &ctl) || !S_ISCHR(ctl.st_mode) ||
            major(ctl.st_rdev) != 10 || minor(ctl.st_rdev) != 236)
            throw std::runtime_error("Invalid device mapper control");
        if (origin.size() <= cache.size() || meta.size() != metadata_size)
            throw std::runtime_error("Invalid origin, cache or metadata sizes");

        DmBuffer create(id_, name_);
        request(DM_DEV_CREATE, create, "Create device mapper mapping");
        owned_ = true;
        try {
            DmBuffer load(id_);
            auto* h = load.header();
            h->target_count = 1;
            auto* target = reinterpret_cast<dm_target_spec*>(load.bytes.data() + h->data_start);
            target->sector_start = 0;
            target->length = origin.size() / 512;
            std::memcpy(target->target_type, "cache", 6);
            const std::string params = meta.id() + " " + cache.id() + " " + origin.id() +
                " 512 1 writethrough smq 0";
            const auto length = sizeof(dm_target_spec) + params.size() + 1;
            const auto padded = (length + 7) & ~std::size_t(7);
            if (padded > load.bytes.size() - h->data_start)
                throw std::runtime_error("Device mapper table too large");
            target->next = static_cast<std::uint32_t>(padded);
            std::memcpy(reinterpret_cast<char*>(target + 1), params.c_str(), params.size() + 1);
            request(DM_TABLE_LOAD, load, "Load cache table");
            DmBuffer resume(id_);
            request(DM_DEV_SUSPEND, resume, "Activate cache table");
            DmBuffer status(id_);
            request(DM_DEV_STATUS, status, "Verify cache mapping");
            if (!(status.header()->flags & DM_ACTIVE_PRESENT_FLAG) ||
                status.header()->target_count != 1)
                throw std::runtime_error("Cache table is not active");
            dev_ = static_cast<dev_t>(status.header()->dev);
            const auto node = device();
            struct stat st {};
            if (lstat(node.c_str(), &st) || !S_ISBLK(st.st_mode) || st.st_rdev != dev_)
                throw std::runtime_error("Device mapper node identity verification failed");
        } catch (...) {
            try { close(); } catch (...) {
                std::cerr << "Mapping rollback failed for " << id_ << '\n';
            }
            throw;
        }
    }
    ~Mapping() {
        if (owned_) {
            try { close(); } catch (const std::exception& e) {
                std::cerr << "Mapping remains active: " << id_ << ": " << e.what() << '\n';
            }
        }
    }
    void close() {
        if (!owned_) return;
        DmBuffer remove(id_);
        // No force, deferred removal or filesystem unmount.
        request(DM_DEV_REMOVE, remove, "Remove cache mapping (unmount it first)");
        owned_ = false;
    }
    std::filesystem::path device() const {
        if (!owned_) throw std::runtime_error("Mapping is closed");
        return "/dev/dm-" + std::to_string(minor(dev_));
    }
};
}

struct StorageSession::Impl {
    Loop origin, cache, metadata;
    Mapping mapping;
    Impl(const std::filesystem::path& a, const std::filesystem::path& b,
         const std::filesystem::path& c)
        : origin(a), cache(b), metadata(c), mapping(origin, cache, metadata) {}
};

StorageSession::StorageSession(const std::filesystem::path& origin,
                               const std::filesystem::path& cache,
                               const std::filesystem::path& metadata)
    : impl_(std::make_unique<Impl>(origin, cache, metadata)) {}
StorageSession::~StorageSession() = default;
std::filesystem::path StorageSession::device() const {
    if (!impl_) throw std::runtime_error("Session is closed");
    return impl_->mapping.device();
}
void StorageSession::close() {
    if (!impl_) return;
    impl_->mapping.close();
    impl_.reset();
}
}
