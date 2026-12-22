// nxm1: POSIX pieces newlib/libnx lack, for the runtime on Horizon.
#include <cerrno>

extern "C" {
// save_journal.cpp locks the save directory against a second runner. Horizon runs one instance of the
// title, so the advisory lock always succeeds.
int flock(int fd, int operation) {
    (void)operation;
    if (fd < 0) {
        errno = EBADF;
        return -1;
    }
    return 0;
}
}
