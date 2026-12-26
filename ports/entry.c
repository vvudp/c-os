#include <elf.h>
#include <stddef.h>

extern int __libc_start_main(int (*)(int, char **, char **), int, char **, void (*)(void),
                             void (*)(void), void (*)(void));
extern int port_main(int, char **, char **);

/* C-OS v1 supplies argv/envp without a Linux auxiliary vector. Keep this
 * process-local vector alive until musl exits. The shell passes no envp. */
int ports_start(int argc, char **argv)
{
    if (argc < 1 || argc > 32) {
        return 1;
    }
    char *args[32 + 9];
    for (int i = 0; i < argc; ++i) {
        args[i] = argv[i];
    }
    args[argc] = NULL;
    args[argc + 1] = "TERM=xterm";
    args[argc + 2] = "HOME=/tmp";
    args[argc + 3] = "PATH=/bin";
    args[argc + 4] = NULL;
    args[argc + 5] = (char *)AT_PAGESZ;
    args[argc + 6] = (char *)4096;
    args[argc + 7] = NULL;
    args[argc + 8] = NULL;
    return __libc_start_main(port_main, argc, args, NULL, NULL, NULL);
}
