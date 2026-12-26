#include <stdio.h>

int main(int argc, char **argv)
{
    const char *name = argc > 1 ? argv[1] : "C-OS";
    printf("Hello, %s! 6 * 7 = %d\n", name, 6 * 7);
    return 0;
}
