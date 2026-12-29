#pragma once
#include <cstdint>
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#include <string>
#include <sys/stat.h>

namespace pmcsplayer {
// Observed on EU v0. The title menu swaps the scan targets, including their sizes.
// Track the role of the GamePad, never the guest allocation address. Re-select
// only on a role change so a manual view selection survives ordinary frames.
struct Display {
    enum class Role { Unknown, Companion, Primary } role = Role::Unknown;
    bool follow(unsigned w, unsigned h, bool& pad) {
        const Role next = w == 1280 && h == 720 ? Role::Primary :
                          w == 854 && h == 480 ? Role::Companion : Role::Unknown;
        if (next == Role::Unknown || next == role) return false;
        role = next;
        pad = role == Role::Primary;
        return true;
    }
};
// Exact preference record produced by EU after choosing GamePad at Press A.
// The game persists further choices itself. Never overwrite an existing setting
// or use the host's dock state to switch to an inaccessible second display.
enum class Preference { Existing, Created, Failed };
inline Preference initial_preference(const std::string& root) {
    const std::string user = root + "/user", file = user + "/cf.bin";
    if (::mkdir(user.c_str(),0700) != 0 && errno != EEXIST) return Preference::Failed;
    int fd=::open(file.c_str(),O_WRONLY|O_CREAT|O_EXCL,0600);
    if (fd < 0) return errno==EEXIST ? Preference::Existing : Preference::Failed;
    constexpr unsigned char cfg[12] = {0,0,0,0,1,0,0,0,0,0,0,0};
    const bool ok = ::write(fd,cfg,sizeof cfg)==sizeof cfg;
    if (::close(fd) != 0 || !ok) {
        ::unlink(file.c_str()); // only our own failed exclusive create
        return Preference::Failed;
    }
    return Preference::Created;
}
}  // namespace pmcsplayer
