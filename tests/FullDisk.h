// POM2 — GPL-3.0-or-later
// A disk that fills, without filling one: while a FullDisk lives, no file of
// this process grows past `bytes` (POSIX RLIMIT_FSIZE; a write past it fails
// with EFBIG once SIGXFSZ is ignored). `available` is false on Windows.

#ifndef POM2_TESTS_FULL_DISK_H
#define POM2_TESTS_FULL_DISK_H

#ifndef _WIN32
#include <csignal>
#include <sys/resource.h>
#endif

namespace pom2test {

#ifdef _WIN32
struct FullDisk {
    static constexpr bool available = false;
    explicit FullDisk(unsigned long long) {}
};
#else
class FullDisk {
public:
    static constexpr bool available = true;
    explicit FullDisk(unsigned long long bytes)
    {
        previous_ = std::signal(SIGXFSZ, SIG_IGN);
        (void)::getrlimit(RLIMIT_FSIZE, &was_);
        rlimit now = was_;
        now.rlim_cur = static_cast<rlim_t>(bytes);
        (void)::setrlimit(RLIMIT_FSIZE, &now);
    }
    ~FullDisk()
    {
        (void)::setrlimit(RLIMIT_FSIZE, &was_);
        (void)std::signal(SIGXFSZ, previous_);
    }
    FullDisk(const FullDisk&) = delete;
    FullDisk& operator=(const FullDisk&) = delete;

private:
    rlimit was_{};
    void (*previous_)(int) = SIG_DFL;
};
#endif

} // namespace pom2test

#endif // POM2_TESTS_FULL_DISK_H
