#include <stdio.h>
#include <string.h>
#include <libtcc.h>
#include "config.h"

int port_main(int argc, char **argv, char **envp)
{
    (void)envp;
    if (argc == 2 && (!strcmp(argv[1], "-v") || !strcmp(argv[1], "--version"))) {
        puts("TinyCC " TCC_VERSION " (C-OS RV64)");
        return 0;
    }

    const char *output = NULL;
    int inputs = 0;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "-o") && !output && i + 1 < argc) {
            output = argv[++i];
        } else if (*argv[i] != '-' && strlen(argv[i]) > 2 &&
                   !strcmp(argv[i] + strlen(argv[i]) - 2, ".c")) {
            ++inputs;
        } else {
            goto usage;
        }
    }
    if (!inputs) {
        goto usage;
    }
    if (!output) {
        output = "a.out";
    }
    const char *ext = strrchr(output, '.');
    if (ext && (!strcmp(ext, ".c") || !strcmp(ext, ".h") || !strcmp(ext, ".o"))) {
        goto usage;
    }

    TCCState *s = tcc_new();
    if (!s) {
        return 1;
    }
    int status = 1;
    if (tcc_set_options(s, "-nostdlib -static -U__linux__ -U__linux") < 0) {
        goto done;
    }
    tcc_define_symbol(s, "__COS__", "1");
    if (tcc_set_output_type(s, TCC_OUTPUT_EXE) < 0 || tcc_add_file(s, "/lib/crt.o") < 0) {
        goto done;
    }
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "-o")) {
            ++i;
        } else if (tcc_add_file(s, argv[i]) < 0) {
            goto done;
        }
    }
    status = tcc_output_file(s, output) < 0;
done:
    tcc_delete(s);
    return status;
usage:
    fputs("usage: cc file.c [more.c ...] [-o program]\n", stderr);
    return 1;
}
