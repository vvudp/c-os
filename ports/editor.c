#include <stddef.h>

extern int vim_main(int, char **);

int port_main(int argc, char **argv, char **envp)
{
    (void)envp;
    /* No runtime directory or rename syscall on the RAM filesystem. */
    char *args[48] = {
        argv[0], "-N", "-u", "NONE", "-n", "--cmd", "set nobackup nowritebackup nofsync"};
    int count = 7;
    for (int i = 1; i < argc; ++i) {
        args[count++] = argv[i];
    }
    return vim_main(count, args);
}

/* The C-OS serial terminal has a fixed geometry. */
void term_set_winsize(int height, int width)
{
    (void)height;
    (void)width;
}
