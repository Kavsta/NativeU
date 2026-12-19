#pragma once

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string_view>
#if defined(__APPLE__)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace nwii::runtime::fsbulk {

// macOS may stage the next sequential chunk asynchronously. The kernel owns
// the pages. This never supplies data to the guest, changes a stream offset,
// or postpones an FS message. The authoritative read still goes through VFS.
inline uint32_t advice_size(uint64_t next, uint64_t length, uint64_t transferred) {
    if (next >= length || transferred < 65536 || next < transferred) return 0;
    return static_cast<uint32_t>(std::min<uint64_t>({length - next, transferred, 262144}));
}

inline bool read_ahead_enabled() {
#if defined(__APPLE__)
    static const bool enabled = [] {
        const char* setting = std::getenv("NWIIU_FS_READ_AHEAD");
        return setting && std::string_view(setting) == "1";
    }();
    return enabled;
#else
    return false;
#endif
}

#if defined(__APPLE__)
inline bool advise_fd(int fd, uint64_t next, uint64_t transferred) {
    struct stat st{};
    if (::fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0) return false;
    const uint32_t size = advice_size(next, static_cast<uint64_t>(st.st_size), transferred);
    if (!size) return false;
    struct radvisory hint{static_cast<off_t>(next), static_cast<int>(size)};
    return ::fcntl(fd, F_RDADVISE, &hint) == 0;
}
#endif

inline void advise_next(const std::filesystem::path& path, uint64_t next, uint64_t transferred) {
#if defined(__APPLE__)
    const int saved = errno;
    const int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
    if (fd >= 0) {
        advise_fd(fd, next, transferred);
        ::close(fd);
    }
    errno = saved;
#else
    (void)path;
    (void)next;
    (void)transferred;
#endif
}

} // namespace nwii::runtime::fsbulk
