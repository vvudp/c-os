#include "line_edit.h"

#include <coslib.h>
#include <cos/syscall.h>
#include <stdbool.h>

/* Leave at least 40 columns for editing on an 80-column terminal. */
#define PROMPT_PATH_COLUMNS 32U
#define PROMPT_CAPACITY (sizeof("cos:$ ") + PROMPT_PATH_COLUMNS)

static char previous_directory[COS_PATH_MAX];

static void make_prompt(char prompt[PROMPT_CAPACITY])
{
    char path[COS_PATH_MAX];
    const char *directory = getcwd(path, sizeof(path));
    if (directory == NULL) {
        directory = "?";
    }
    size_t length = strlen(directory);
    size_t at = 4;
    if (length > PROMPT_PATH_COLUMNS) {
        prompt[at++] = '.';
        prompt[at++] = '.';
        prompt[at++] = '.';
        directory += length - (PROMPT_PATH_COLUMNS - 3);
    }
    prompt[0] = 'c';
    prompt[1] = 'o';
    prompt[2] = 's';
    prompt[3] = ':';
    while (*directory != '\0') {
        unsigned char byte = (unsigned char)*directory++;
        prompt[at++] = byte >= ' ' && byte <= '~' ? (char)byte : '?';
    }
    prompt[at++] = '$';
    prompt[at++] = ' ';
    prompt[at] = '\0';
}

static const char *error_message(int error)
{
    switch (error) {
    case COS_ENOENT: return "no such file or directory";
    case COS_ENOTDIR: return "not a directory";
    case COS_EISDIR: return "is a directory";
    case COS_EEXIST: return "already exists";
    case COS_ENOTEMPTY: return "directory not empty";
    case COS_ENAMETOOLONG: return "path too long";
    case COS_ERANGE: return "result too large";
    case COS_EINVAL: return "invalid argument";
    case COS_EROFS: return "read-only file system";
    case COS_ENOSPC: return "no space left";
    case COS_ENOMEM: return "out of memory";
    case COS_EBUSY: return "resource busy";
    case COS_E2BIG: return "too many arguments";
    case COS_ENOEXEC: return "cannot execute program";
    case COS_EIO: return "I/O error";
    default: return "command failed";
    }
}

static void print(const char *text)
{
    write(1, text, strlen(text));
}

static int list(const char *path)
{
    int fd = open(*path != '\0' ? path : ".", COS_O_RDONLY | COS_O_DIRECTORY);
    if (fd < 0) {
        return -1;
    }
    struct cos_dirent entry;
    int read_entry;
    while ((read_entry = readdir(fd, &entry)) > 0) {
        print(entry.name);
        puts(entry.type == COS_DT_DIR ? "/" : "");
    }
    return close(fd) == 0 && read_entry == 0 ? 0 : -1;
}

static int cat(const char *path)
{
    int fd = open(path, COS_O_RDONLY);
    if (fd < 0) {
        return -1;
    }
    char buffer[256];
    long length;
    while ((length = read(fd, buffer, sizeof(buffer))) > 0) {
        if (write(1, buffer, (size_t)length) != length) {
            close(fd);
            return -1;
        }
    }
    return close(fd) == 0 && length == 0 ? 0 : -1;
}

static char *split(char *word)
{
    while (*word != '\0' && *word != ' ') {
        ++word;
    }
    if (*word != '\0') {
        *word++ = '\0';
    }
    while (*word == ' ') {
        ++word;
    }
    return word;
}

static int write_file(char *path)
{
    const char *text = split(path);
    int fd = open(path, COS_O_WRONLY | COS_O_CREAT | COS_O_TRUNC);
    if (fd < 0) {
        return -1;
    }
    size_t length = strlen(text);
    bool written = write(fd, text, length) == (long)length && write(fd, "\n", 1) == 1;
    return close(fd) == 0 && written ? 0 : -1;
}

static int external(const char *command, char *argument)
{
    const char *argv[17] = {command};
    unsigned int count = 1;
    while (*argument != 0) {
        if (count == 16) {
            errno = COS_E2BIG;
            return -1;
        }
        argv[count++] = argument;
        argument = split(argument);
    }

    char path[COS_PATH_MAX] = "/bin/";
    bool has_slash = false;
    size_t length = 0;
    while (command[length] != 0) {
        has_slash |= command[length] == '/';
        ++length;
    }
    if (!has_slash) {
        if (length >= sizeof(path) - 5) {
            errno = COS_ENAMETOOLONG;
            return -1;
        }
        for (size_t i = 0; i <= length; ++i) {
            path[5 + i] = command[i];
        }
    }

    int pid = fork();
    if (pid == 0) {
        execve(has_slash ? command : path, argv, NULL);
        _exit(127);
    }
    if (pid < 0) {
        return -1;
    }
    uint32_t status;
    int waited;
    do {
        waited = waitpid(pid, &status, 0);
    } while (waited < 0 && errno == COS_EINTR);
    if (waited != pid) {
        return -1;
    }
    errno = COS_WIFEXITED(status) && COS_WEXITSTATUS(status) == 127 ? COS_ENOEXEC : 0;
    return status == 0 ? 0 : -1;
}

static int change_directory(const char *argument)
{
    bool back = strcmp(argument, "-") == 0;
    if (back && previous_directory[0] == '\0') {
        puts("cd: no previous directory");
        return 0;
    }
    const char *destination = back ? previous_directory : (*argument != '\0' ? argument : "/");
    char old[COS_PATH_MAX] = {0};
    bool have_old = getcwd(old, sizeof(old)) != NULL;
    if (chdir(destination) < 0) {
        return -1;
    }
    if (back) {
        puts(destination);
    }
    size_t i = 0;
    if (have_old) {
        for (; old[i] != '\0'; ++i) {
            previous_directory[i] = old[i];
        }
    }
    previous_directory[i] = '\0';
    return 0;
}

static int execute(const char *command, char *argument)
{
    if (strcmp(command, "ls") == 0) {
        return list(argument);
    }
    if (strcmp(command, "cat") == 0) {
        return cat(argument);
    }
    if (strcmp(command, "write") == 0) {
        return write_file(argument);
    }
    if (strcmp(command, "mkdir") == 0) {
        return mkdir(argument);
    }
    if (strcmp(command, "rm") == 0) {
        return unlink(argument);
    }
    if (strcmp(command, "rmdir") == 0) {
        return rmdir(argument);
    }
    if (strcmp(command, "echo") == 0) {
        return puts(argument);
    }
    if (strcmp(command, "cd") == 0) {
        return change_directory(argument);
    }
    if (strcmp(command, "pwd") == 0) {
        char path[COS_PATH_MAX];
        return getcwd(path, sizeof(path)) != NULL ? puts(path) : -1;
    }
    if (strcmp(command, "touch") == 0) {
        int fd = open(argument, COS_O_CREAT | COS_O_WRONLY);
        return fd < 0 ? -1 : close(fd);
    }
    if (strcmp(command, "history") == 0) {
        return history_show();
    }
    if (strcmp(command, "clear") == 0) {
        print("\033[2J\033[H");
        return 0;
    }
    if (strcmp(command, "help") == 0) {
        return puts("help ls cd pwd cat write touch mkdir rm rmdir echo history clear exit. Try man shell.");
    }
    return external(command, argument);
}

int main(void)
{
    char line[COS_PATH_MAX];
    for (;;) {
        char prompt[PROMPT_CAPACITY];
        make_prompt(prompt);
        if (!line_read(prompt, line)) {
            return 0;
        }
        char *command = line;
        while (*command == ' ') {
            ++command;
        }
        history_add(command);
        char *argument = split(command);
        if (strcmp(command, "exit") == 0) {
            return 0;
        }
        if (*command != '\0') {
            errno = 0;
            if (execute(command, argument) < 0) {
                const char *message = error_message(errno);
                print(command);
                print(": ");
                puts(message);
            }
        }
    }
}
