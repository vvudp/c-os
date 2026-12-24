#include <coslib.h>

int main(int argc, const char *const argv[])
{
    for (int i = 1; i < argc; ++i) {
        size_t length = strlen(argv[i]);
        if ((i != 1 && write(1, " ", 1) != 1) || write(1, argv[i], length) != (long)length) {
            return 1;
        }
    }
    return write(1, "\n", 1) == 1 ? 0 : 1;
}
