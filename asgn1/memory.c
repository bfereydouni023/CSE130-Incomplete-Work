#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { BUFFER_SIZE = 16384 };

typedef enum { SUCCESS,
    INVALID_COMMAND,
    OPERATION_FAILED } Result;

typedef struct {
    unsigned char data[BUFFER_SIZE];
    size_t next;
    size_t end;
} Input;

static ssize_t read_retry(int fd, void* buffer, size_t count)
{
    ssize_t bytes;
    do {
        bytes = read(fd, buffer, count);
    } while (bytes < 0 && errno == EINTR);
    return bytes;
}

static Result write_all(int fd, const unsigned char* data, size_t count)
{
    while (count > 0) {
        ssize_t bytes = write(fd, data, count);
        if (bytes < 0 && errno == EINTR)
            continue;
        if (bytes <= 0)
            return OPERATION_FAILED;
        data += bytes;
        count -= (size_t)bytes;
    }
    return SUCCESS;
}

static ssize_t refill(Input* input)
{
    ssize_t bytes = read_retry(STDIN_FILENO, input->data, sizeof(input->data));
    input->next = 0;
    input->end = bytes > 0 ? (size_t)bytes : 0;
    return bytes;
}

static Result read_line(Input* input, char* line, size_t capacity)
{
    size_t length = 0;
    for (;;) {
        if (input->next == input->end) {
            ssize_t bytes = refill(input);
            if (bytes <= 0)
                return bytes == 0 ? INVALID_COMMAND : OPERATION_FAILED;
        }
        unsigned char byte = input->data[input->next++];
        if (byte == '\n') {
            line[length] = '\0';
            return length > 0 ? SUCCESS : INVALID_COMMAND;
        }
        if (byte == '\0' || length == capacity - 1)
            return INVALID_COMMAND;
        line[length++] = (char)byte;
    }
}

static Result read_length(Input* input, uintmax_t* length)
{
    // Parse incrementally so leading zeroes do not require an unbounded buffer.
    *length = 0;
    int has_digit = 0;
    for (;;) {
        if (input->next == input->end) {
            ssize_t bytes = refill(input);
            if (bytes <= 0)
                return bytes == 0 ? INVALID_COMMAND : OPERATION_FAILED;
        }
        unsigned char byte = input->data[input->next++];
        if (byte == '\n')
            return has_digit ? SUCCESS : INVALID_COMMAND;
        if (byte < '0' || byte > '9')
            return INVALID_COMMAND;
        unsigned int digit = byte - '0';
        if (*length > (UINTMAX_MAX - digit) / 10)
            return INVALID_COMMAND;
        *length = *length * 10 + digit;
        has_digit = 1;
    }
}

static Result get_file(Input* input, const char* path)
{
    if (input->next != input->end)
        return INVALID_COMMAND;
    ssize_t trailing = refill(input);
    if (trailing != 0)
        return trailing > 0 ? INVALID_COMMAND : OPERATION_FAILED;

    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        if (errno == ENOENT || errno == ENOTDIR || errno == ENAMETOOLONG)
            return INVALID_COMMAND;
        return OPERATION_FAILED;
    }

    struct stat info;
    Result result = SUCCESS;
    if (fstat(fd, &info) < 0)
        result = OPERATION_FAILED;
    else if (S_ISDIR(info.st_mode))
        result = INVALID_COMMAND;

    while (result == SUCCESS) {
        ssize_t bytes = read_retry(fd, input->data, sizeof(input->data));
        if (bytes <= 0) {
            if (bytes < 0)
                result = OPERATION_FAILED;
            break;
        }
        result = write_all(STDOUT_FILENO, input->data, (size_t)bytes);
    }
    if (close(fd) < 0 && result == SUCCESS)
        result = OPERATION_FAILED;
    return result;
}

static Result set_file(Input* input, const char* path)
{
    uintmax_t remaining;
    Result result = read_length(input, &remaining);
    if (result != SUCCESS)
        return result;

    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0)
        return errno == ENAMETOOLONG ? INVALID_COMMAND : OPERATION_FAILED;

    while (remaining > 0 && result == SUCCESS) {
        if (input->next == input->end) {
            ssize_t bytes = refill(input);
            if (bytes <= 0) {
                if (bytes < 0)
                    result = OPERATION_FAILED;
                break;
            }
        }
        size_t count = input->end - input->next;
        if (remaining < count)
            count = (size_t)remaining;
        result = write_all(fd, input->data + input->next, count);
        input->next += count;
        remaining -= count;
    }
    if (close(fd) < 0)
        result = OPERATION_FAILED;
    if (result == SUCCESS)
        result = write_all(STDOUT_FILENO, (const unsigned char*)"OK\n", 3);
    return result;
}

static Result run_command(void)
{
    Input input = { 0 };
    char command[4];
    char path[PATH_MAX];

    Result result = read_line(&input, command, sizeof(command));
    if (result != SUCCESS)
        return result;
    int is_get = strcmp(command, "get") == 0;
    if (!is_get && strcmp(command, "set") != 0)
        return INVALID_COMMAND;
    result = read_line(&input, path, sizeof(path));
    if (result != SUCCESS)
        return result;
    return is_get ? get_file(&input, path) : set_file(&input, path);
}

int main(void)
{
    // Let write() report a closed pipe so we can emit the required error.
    Result result = signal(SIGPIPE, SIG_IGN) == SIG_ERR ? OPERATION_FAILED
                                                        : run_command();
    if (result == SUCCESS)
        return 0;

    const char* message = result == INVALID_COMMAND ? "Invalid Command\n"
                                                    : "Operation Failed\n";
    write_all(STDERR_FILENO, (const unsigned char*)message, strlen(message));
    return 1;
}
