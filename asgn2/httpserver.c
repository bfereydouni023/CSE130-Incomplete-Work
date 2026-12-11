#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE

#include "iowrapper.h"
#include "listener_socket.h"
#include "protocol.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

typedef enum {
    OK = 200,
    CREATED = 201,
    BAD_REQUEST = 400,
    FORBIDDEN = 403,
    NOT_FOUND = 404,
    INTERNAL_ERROR = 500,
    NOT_IMPLEMENTED = 501,
    VERSION_NOT_SUPPORTED = 505
} Status;

typedef struct {
    bool put;
    char filename[64];
    size_t content_length;
} Request;

static bool letter(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static bool digit(unsigned char c)
{
    return c >= '0' && c <= '9';
}

static bool name_char(unsigned char c)
{
    return letter(c) || digit(c) || c == '.' || c == '-';
}

static bool decimal(const char* text, size_t* value)
{
    *value = 0;
    if (!*text)
        return false;
    for (; *text; ++text) {
        if (!digit(*text) || *value > (SIZE_MAX - (*text - '0')) / 10)
            return false;
        *value = *value * 10 + (*text - '0');
    }
    return true;
}

static Status parse_request(char* header, Request* request)
{
    char* line_end = strstr(header, "\r\n");
    *line_end = '\0';

    char* uri = strchr(header, ' ');
    if (!uri)
        return BAD_REQUEST;
    *uri++ = '\0';
    char* version = strchr(uri, ' ');
    if (!version)
        return BAD_REQUEST;
    *version++ = '\0';

    size_t method_length = strlen(header);
    size_t uri_length = strlen(uri);
    if (method_length < 1 || method_length > 8 || uri_length < 2
        || uri_length > 64 || uri[0] != '/')
        return BAD_REQUEST;
    for (const char* c = header; *c; ++c)
        if (!letter(*c))
            return BAD_REQUEST;
    for (const char* c = uri + 1; *c; ++c)
        if (!name_char(*c))
            return BAD_REQUEST;
    if (strlen(version) != 8 || strncmp(version, "HTTP/", 5) != 0
        || !digit(version[5]) || version[6] != '.' || !digit(version[7]))
        return BAD_REQUEST;

    const char* length = NULL;
    char* field = line_end + 2;
    while (strncmp(field, "\r\n", 2) != 0) {
        line_end = strstr(field, "\r\n");
        *line_end = '\0';
        char* colon = strchr(field, ':');
        if (!colon || colon[1] != ' ')
            return BAD_REQUEST;
        *colon = '\0';
        char* value = colon + 2;
        size_t key_length = strlen(field);
        size_t value_length = strlen(value);
        if (key_length < 1 || key_length > 128 || value_length < 1
            || value_length > 128)
            return BAD_REQUEST;
        for (const char* c = field; *c; ++c)
            if (!name_char(*c))
                return BAD_REQUEST;
        for (const unsigned char* c = (const unsigned char*)value; *c; ++c)
            if (*c < ' ' || *c > '~')
                return BAD_REQUEST;
        if (strcmp(field, "Content-Length") == 0)
            length = value;
        field = line_end + 2;
    }

    if (length && !decimal(length, &request->content_length))
        return BAD_REQUEST;
    if (strcmp(version, HTTP_VERSION) != 0)
        return VERSION_NOT_SUPPORTED;
    request->put = strcmp(header, "PUT") == 0;
    if (!request->put && strcmp(header, "GET") != 0)
        return NOT_IMPLEMENTED;
    if (request->put ? !length : request->content_length != 0)
        return BAD_REQUEST;
    memcpy(request->filename, uri + 1, uri_length);
    return OK;
}

static size_t read_header(int fd, char* buffer, size_t* used)
{
    *used = 0;
    size_t scan = 0;
    while (*used < MAX_HEADER_LEN) {
        ssize_t count = read(fd, buffer + *used, MAX_HEADER_LEN - *used);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            break;
        *used += (size_t)count;
        for (; scan + 4 <= *used; ++scan)
            if (memcmp(buffer + scan, "\r\n\r\n", 4) == 0)
                return scan + 4;
    }
    return 0;
}

static const char* status_phrase(Status status)
{
    switch (status) {
    case OK:
        return "OK";
    case CREATED:
        return "Created";
    case BAD_REQUEST:
        return "Bad Request";
    case FORBIDDEN:
        return "Forbidden";
    case NOT_FOUND:
        return "Not Found";
    case NOT_IMPLEMENTED:
        return "Not Implemented";
    case VERSION_NOT_SUPPORTED:
        return "Version Not Supported";
    case INTERNAL_ERROR:
        return "Internal Server Error";
    }
    return "Internal Server Error";
}

static bool send_header(int fd, Status status, uintmax_t length)
{
    char header[128];
    int size = snprintf(header, sizeof(header),
        HTTP_VERSION " %d %s\r\nContent-Length: %" PRIuMAX "\r\n\r\n",
        status, status_phrase(status), length);
    return size > 0 && (size_t)size < sizeof(header)
        && write_n_bytes(fd, header, (size_t)size) == size;
}

static void send_status(int fd, Status status)
{
    char body[32];
    int size = snprintf(body, sizeof(body), "%s\n", status_phrase(status));
    if (size > 0 && (size_t)size < sizeof(body) && send_header(fd, status, (size_t)size))
        write_n_bytes(fd, body, (size_t)size);
}

static Status file_error(int error)
{
    switch (error) {
    case ENOENT:
        return NOT_FOUND;
    case EACCES:
    case EPERM:
    case EISDIR:
    case ELOOP:
    case EROFS:
        return FORBIDDEN;
    default:
        return INTERNAL_ERROR;
    }
}

static void get_file(int conn, const char* filename)
{
    int file = open(filename, O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    if (file < 0) {
        send_status(conn, file_error(errno));
        return;
    }

    struct stat info;
    if (fstat(file, &info) < 0)
        send_status(conn, INTERNAL_ERROR);
    else if (!S_ISREG(info.st_mode))
        send_status(conn, FORBIDDEN);
    else if (send_header(conn, OK, (uintmax_t)info.st_size))
        pass_n_bytes(file, conn, (size_t)info.st_size);
    close(file);
}

static Status put_target(const char* filename, mode_t* mode)
{
    int file = open(filename, O_WRONLY | O_NONBLOCK | O_NOFOLLOW);
    if (file < 0)
        return errno == ENOENT ? CREATED : file_error(errno);

    struct stat info;
    int result = fstat(file, &info);
    close(file);
    if (result < 0)
        return INTERNAL_ERROR;
    if (!S_ISREG(info.st_mode))
        return FORBIDDEN;
    *mode = info.st_mode & 0777;
    return OK;
}

static Status receive_body(int conn, int file, char* buffer, size_t buffered, size_t length)
{
    size_t chunk = buffered < length ? buffered : length;
    if (chunk && write_n_bytes(file, buffer, chunk) != (ssize_t)chunk)
        return INTERNAL_ERROR;

    size_t remaining = length - chunk;
    while (remaining > 0) {
        chunk = remaining > MAX_HEADER_LEN ? MAX_HEADER_LEN : remaining;
        ssize_t count = read_n_bytes(conn, buffer, chunk);
        if (count != (ssize_t)chunk)
            return BAD_REQUEST;
        if (write_n_bytes(file, buffer, chunk) != count)
            return INTERNAL_ERROR;
        remaining -= chunk;
    }
    return OK;
}

static Status put_file(int conn, const Request* request, char* buffer, size_t buffered,
    mode_t new_mode)
{
    mode_t mode = new_mode;
    Status target = put_target(request->filename, &mode);
    if (target != OK && target != CREATED)
        return target;

    // Stage the replacement so a short upload leaves the destination intact.
    char temporary[] = ".httpserver-XXXXXX";
    int file = mkstemp(temporary);
    if (file < 0)
        return file_error(errno);

    Status result = receive_body(conn, file, buffer, buffered, request->content_length);
    if (result == OK && fchmod(file, mode) < 0)
        result = INTERNAL_ERROR;
    if (close(file) < 0 && result == OK)
        result = INTERNAL_ERROR;
    if (result == OK) {
        if (rename(temporary, request->filename) == 0)
            return target;
        result = file_error(errno);
    }
    unlink(temporary);
    return result;
}

static void handle_connection(int conn, mode_t new_mode)
{
    char buffer[MAX_HEADER_LEN + 1];
    size_t used;
    size_t header_size = read_header(conn, buffer, &used);
    if (!header_size || memchr(buffer, '\0', header_size)) {
        send_status(conn, BAD_REQUEST);
        return;
    }

    // Terminate the header without losing any bytes already read from the body.
    char first_body_byte = used > header_size ? buffer[header_size] : '\0';
    buffer[header_size] = '\0';
    Request request = { 0 };
    Status result = parse_request(buffer, &request);
    buffer[header_size] = first_body_byte;
    if (result != OK)
        send_status(conn, result);
    else if (request.put) {
        size_t buffered = used - header_size;
        memmove(buffer, buffer + header_size, buffered);
        send_status(conn, put_file(conn, &request, buffer, buffered, new_mode));
    } else {
        get_file(conn, request.filename);
    }
}

static void close_connection(int conn)
{
    // Finish sending the response before discarding surplus request bytes.
    // A bounded, nonblocking drain avoids waiting for a client to close.
    shutdown(conn, SHUT_WR);
    char discard[MAX_HEADER_LEN];
    for (size_t i = 0; i < 32; ++i)
        if (recv(conn, discard, sizeof(discard), MSG_DONTWAIT) <= 0)
            break;
    close(conn);
}

int main(int argc, char** argv)
{
    size_t port;
    Listener_Socket_t* listener = NULL;
    if (argc == 2 && decimal(argv[1], &port) && port > 0 && port <= 65535)
        listener = ls_new((int)port);
    if (!listener) {
        char message[] = "Invalid Port\n";
        write_n_bytes(STDERR_FILENO, message, sizeof(message) - 1);
        return EXIT_FAILURE;
    }

    signal(SIGPIPE, SIG_IGN);
    mode_t mask = umask(0);
    umask(mask);
    for (;;) {
        int conn = ls_accept(listener);
        if (conn >= 0) {
            handle_connection(conn, 0666 & ~mask);
            close_connection(conn);
        } else if (errno != EINTR && errno != ECONNABORTED) {
            break;
        }
    }
    ls_delete(&listener);
    return EXIT_FAILURE;
}
