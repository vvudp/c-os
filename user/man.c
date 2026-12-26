#include <coslib.h>
#include <stdbool.h>

struct manual_page {
    const char *name;
    const char *text;
};

static const struct manual_page pages[] = {
#ifdef COS_DEVELOPMENT
    {"vim", "VIM(1) - edit a text file\n"
            "SYNOPSIS\n  vim hello.c\n"
            "DESCRIPTION\n  Press i to insert text and Esc to return to normal mode.\n"
            "  Type :wq and press Enter to save and quit. Use :q! to discard changes.\n"
            "  Files live in RAM until the machine stops. See man cc to build a program."},
    {"cc", "CC(1) - compile and link C programs with TinyCC\n"
           "SYNOPSIS\n  cc file.c [more.c ...] [-o program]\n"
           "EXAMPLE\n  cd /tmp\n  cc /examples/hello.c -o hello\n  ./hello\n"
           "DESCRIPTION\n  Output defaults to a.out. Use ./a.out to run it.\n"
           "  This RV64 port supports integer C and a small library. See /include."},
#endif
    {"shell", "SHELL(1) - interactive command interpreter\n"
              "SYNOPSIS\n"
              "  <command> [arguments]\n"
              "DESCRIPTION\n"
              "  Run a builtin or a program from /bin. Arguments are separated by spaces.\n"
              "  Up/Down and Ctrl+P/Ctrl+N recall commands. Home/End and Ctrl+A/Ctrl+E move\n"
              "  to the start/end. Ctrl+Left/Right or Alt+B/Alt+F move by word.\n"
              "  Ctrl+U clears to the start, Ctrl+K clears to the end, and Ctrl+W\n"
              "  erases the previous word. Ctrl+L redraws the screen.\n"
              "  Ctrl+C cancels the current line. Ctrl+D on an empty line exits.\n"
              "SEE ALSO\n  man history, man cd, man tty"},
    {"history", "HISTORY(1) - show commands from this shell session\n"
                "SYNOPSIS\n  history\n"
                "DESCRIPTION\n  Show the last 32 nonempty commands. Consecutive duplicates are omitted.\n"
                "  Use Up and Down to recall a command and edit it before running it."},
    {"tty", "TTY(4) - serial terminal\n"
            "FILES\n  /dev/console, /dev/ttyS0\n"
            "DESCRIPTION\n  Both paths access the shared console byte stream. The shell handles\n"
            "  ANSI key sequences and command editing. Output uses CRLF."},
    {"man", "MAN(1) - read an installed manual page\n"
            "SYNOPSIS\n  man PAGE\n  man --list\n"
            "DESCRIPTION\n  Display a page or list the available pages."},
    {"cd", "CD(1) - change the current directory\n"
           "SYNOPSIS\n  cd [DIRECTORY | -]\n"
           "DESCRIPTION\n  With no argument, change to the root directory. Use cd - to switch\n"
           "  to the previous directory. The prompt shows the current directory."},
    {"clear", "CLEAR(1) - clear the terminal display\nSYNOPSIS\n  clear"},
    {"pwd", "PWD(1) - print the current directory\nSYNOPSIS\n  pwd"},
    {"ls", "LS(1) - list directory entries\nSYNOPSIS\n  ls [DIRECTORY]"},
    {"cat", "CAT(1) - write a file to the terminal\nSYNOPSIS\n  cat FILE"},
    {"write", "WRITE(1) - replace a file's contents\nSYNOPSIS\n  write FILE TEXT"},
    {"touch", "TOUCH(1) - create an empty file if it does not exist\nSYNOPSIS\n  touch FILE"},
    {"mkdir", "MKDIR(1) - create a directory\nSYNOPSIS\n  mkdir DIRECTORY"},
    {"rm", "RM(1) - unlink a file\nSYNOPSIS\n  rm FILE"},
    {"rmdir", "RMDIR(1) - remove an empty directory\nSYNOPSIS\n  rmdir DIRECTORY"},
    {"echo", "ECHO(1) - print text\nSYNOPSIS\n  echo [TEXT]"},
    {"exit", "EXIT(1) - leave the shell\nSYNOPSIS\n  exit"},
};

int main(int argc, const char **argv)
{
    if (argc != 2) {
        puts("Usage: man PAGE | man --list");
        return 1;
    }
    bool list = strcmp(argv[1], "--list") == 0;
    for (size_t i = 0; i < sizeof(pages) / sizeof(pages[0]); ++i) {
        if (list) {
            if (puts(pages[i].name) < 0) {
                return 1;
            }
        } else if (strcmp(argv[1], pages[i].name) == 0) {
            return puts(pages[i].text) < 0;
        }
    }
    if (!list) {
        puts("No manual page for the requested topic.");
        return 1;
    }
    return 0;
}
