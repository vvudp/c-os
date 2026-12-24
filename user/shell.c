#include <coslib.h>
#include <cos/syscall.h>
#include <stdbool.h>

static void print(const char *text)
{
    write(1, text, strlen(text));
}

static bool read_line(char line[COS_PATH_MAX])
{
    size_t used = 0;
    bool overflow = false;
    struct cos_pollfd input = {.fd = 0, .events = COS_POLLIN};
    for (;;) {
        if (poll(&input, 1, -1) < 0 || (input.revents & (COS_POLLERR | COS_POLLNVAL)) != 0) {
            return false;
        }
        char c;
        long count = read(0, &c, 1);
        if (count < 0 && errno == COS_EAGAIN) {
            continue;
        }
        if (count <= 0) {
            return false;
        }
        if (c == '\r' || c == '\n') {
            print("\r\n");
            if (overflow) {
                puts("line too long");
                used = 0;
            }
            line[used] = '\0';
            return true;
        }
        if (c == '\b' || c == 127) {
            if (used != 0) {
                --used;
                print("\b \b");
            }
        } else if (c >= ' ' && c <= '~') {
            if (used < COS_PATH_MAX - 1) {
                line[used++] = c;
                write(1, &c, 1);
            } else {
                overflow = true;
            }
        }
    }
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
    return waited == pid && status == 0 ? 0 : -1;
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
        return chdir(*argument != 0 ? argument : "/");
    }
    if (strcmp(command, "pwd") == 0) {
        char path[COS_PATH_MAX];
        return getcwd(path, sizeof(path)) != NULL ? puts(path) : -1;
    }
    if (strcmp(command, "touch") == 0) {
        int fd = open(argument, COS_O_CREAT | COS_O_WRONLY);
        return fd < 0 ? -1 : close(fd);
    }
    if (strcmp(command, "help") == 0) {
        return puts("help ls cd pwd cat write touch mkdir rm rmdir echo exit. External programs are in /bin.");
    }
    return external(command, argument);
}

int main(void)
{
    char line[COS_PATH_MAX];
    for (;;) {
        print("cos$ ");
        if (!read_line(line)) {
            return 0;
        }
        char *command = line;
        while (*command == ' ') {
            ++command;
        }
        char *argument = split(command);
        if (strcmp(command, "exit") == 0) {
            return 0;
        }
        if (*command != '\0' && execute(command, argument) < 0) {
            puts("command failed");
        }
    }
}
