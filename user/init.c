#include <coslib.h>
#include <cos/syscall.h>

int main(int argc, const char **argv)
{
    if (argc != 1 || argv[0] == NULL || getpid() <= 0) {
        return 1;
    }
    if (mkdir("/tmp") < 0 && errno != COS_EEXIST) {
        return 2;
    }
    return puts("C-OS: userspace is running") == 0 ? 0 : 3;
}
