#include <cerrno>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>

extern "C" int open(char const *path, int flags, ...)
{
    mode_t mode = 0;
    if (flags & O_CREAT)
    {
        va_list arguments;
        va_start(arguments, flags);
        mode = va_arg(arguments, mode_t);
        va_end(arguments);
    }
    if (std::strcmp(path, "/run") == 0)
    {
        auto fixture = std::getenv("NANABOX_ENVLOCK_TEST_RUN");
        if (!fixture)
        {
            errno = ENOENT;
            return -1;
        }
        path = fixture;
    }
    return static_cast<int>(::syscall(SYS_openat, AT_FDCWD, path, flags, mode));
}
