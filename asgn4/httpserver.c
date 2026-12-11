#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE

#include "iowrapper.h"
#include "listener_socket.h"
#include "protocol.h"
#include "queue.h"
#include "rwlock.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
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
    char method[9];
    char filename[64];
    char request_id[129];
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
    memcpy(request->method, header, method_length + 1);
    memcpy(request->filename, uri + 1, uri_length);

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
        if (strcasecmp(field, "RequestID") == 0 || strcasecmp(field, "Request-Id") == 0)
            memcpy(request->request_id, value, value_length + 1);
        field = line_end + 2;
    }

    if (length && !decimal(length, &request->content_length))
        return BAD_REQUEST;
    if (strlen(version) != 8 || strncmp(version, "HTTP/", 5) != 0
        || !digit(version[5]) || version[6] != '.' || !digit(version[7]))
        return BAD_REQUEST;
    if (strcmp(version, HTTP_VERSION) != 0)
        return VERSION_NOT_SUPPORTED;
    request->put = strcmp(header, "PUT") == 0;
    if (!request->put && strcmp(header, "GET") != 0)
        return NOT_IMPLEMENTED;
    if (request->put ? !length : request->content_length != 0)
        return BAD_REQUEST;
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

typedef struct UriLock {
    struct UriLock* next;
    rwlock_t* lock;
    size_t users;
    char filename[64];
} UriLock;

static UriLock* uri_locks;
static pthread_mutex_t uri_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t audit_mutex = PTHREAD_MUTEX_INITIALIZER;

static bool same_filename(const char* left, const char* right)
{
#ifdef __APPLE__
    // A case-insensitive volume can resolve two spellings to the same entry.
    return strcasecmp(left, right) == 0;
#else
    return strcmp(left, right) == 0;
#endif
}

static UriLock* retain_uri(const char* filename)
{
    pthread_mutex_lock(&uri_mutex);
    UriLock* entry = uri_locks;
    while (entry && !same_filename(entry->filename, filename))
        entry = entry->next;
    if (!entry) {
        entry = malloc(sizeof(*entry));
        if (entry) {
            entry->lock = rwlock_new(N_WAY, 1);
            if (entry->lock) {
                strcpy(entry->filename, filename);
                entry->users = 0;
                entry->next = uri_locks;
                uri_locks = entry;
            } else {
                free(entry);
                entry = NULL;
            }
        }
    }
    if (entry)
        ++entry->users;
    pthread_mutex_unlock(&uri_mutex);
    return entry;
}

static void release_uri(UriLock* entry)
{
    pthread_mutex_lock(&uri_mutex);
    if (--entry->users == 0) {
        UriLock** link = &uri_locks;
        while (*link != entry)
            link = &(*link)->next;
        *link = entry->next;
        rwlock_delete(&entry->lock);
        free(entry);
    }
    pthread_mutex_unlock(&uri_mutex);
}

static void audit(const Request* request, Status status)
{
    char line[256];
    int length = snprintf(line, sizeof(line), "%s,/%s,%d,%s\n",
        request->method[0] ? request->method : "-", request->filename, status,
        request->request_id[0] ? request->request_id : "0");
    if (length > 0 && (size_t)length < sizeof(line)) {
        pthread_mutex_lock(&audit_mutex);
        write_n_bytes(STDERR_FILENO, line, (size_t)length);
        pthread_mutex_unlock(&audit_mutex);
    }
}

static Status open_snapshot(const char* filename, int* file, off_t* size)
{
    *file = open(filename, O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    if (*file < 0)
        return file_error(errno);

    struct stat info;
    if (fstat(*file, &info) < 0)
        return INTERNAL_ERROR;
    if (!S_ISREG(info.st_mode))
        return FORBIDDEN;
    *size = info.st_size;
    return OK;
}

static void get_file(int conn, const Request* request)
{
    UriLock* entry = retain_uri(request->filename);
    if (!entry) {
        audit(request, INTERNAL_ERROR);
        send_status(conn, INTERNAL_ERROR);
        return;
    }

    int file;
    off_t size = 0;
    reader_lock(entry->lock);
    Status result = open_snapshot(request->filename, &file, &size);
    audit(request, result);
    reader_unlock(entry->lock);
    release_uri(entry);

    // PUT replaces the directory entry, so an open descriptor keeps this
    // request's version of the file even if another worker commits a PUT.
    if (result != OK)
        send_status(conn, result);
    else if (send_header(conn, OK, (uintmax_t)size))
        pass_n_bytes(file, conn, (size_t)size);
    if (file >= 0)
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

static Status commit_upload(const Request* request, const char* temporary,
    int file, mode_t new_mode)
{
    mode_t mode = new_mode;
    Status result = put_target(request->filename, &mode);
    if (result != OK && result != CREATED)
        return result;
    if (fchmod(file, mode) < 0)
        return INTERNAL_ERROR;
    if (rename(temporary, request->filename) < 0)
        return file_error(errno);
    return result;
}

static void put_file(int conn, const Request* request, char* buffer, size_t buffered,
    mode_t new_mode)
{
    // The underscore keeps the temporary file outside the URI grammar.
    char temporary[] = "._httpserver-XXXXXX";
    int file = mkstemp(temporary);
    Status result = file < 0 ? file_error(errno)
                             : receive_body(conn, file, buffer, buffered, request->content_length);
    UriLock* entry = NULL;
    if (result == OK) {
        entry = retain_uri(request->filename);
        if (entry) {
            writer_lock(entry->lock);
            result = commit_upload(request, temporary, file, new_mode);
        } else {
            result = INTERNAL_ERROR;
        }
    }
    audit(request, result);
    if (entry) {
        writer_unlock(entry->lock);
        release_uri(entry);
    }

    if (file >= 0) {
        close(file);
        if (result != OK && result != CREATED)
            unlink(temporary);
    }
    send_status(conn, result);
}

static void handle_connection(int conn, mode_t new_mode)
{
    char buffer[MAX_HEADER_LEN + 1];
    size_t used;
    size_t header_size = read_header(conn, buffer, &used);
    Request request = { 0 };
    if (!header_size || memchr(buffer, '\0', header_size)) {
        if (used > 0)
            audit(&request, BAD_REQUEST);
        send_status(conn, BAD_REQUEST);
        return;
    }

    char first_body_byte = used > header_size ? buffer[header_size] : '\0';
    buffer[header_size] = '\0';
    Status result = parse_request(buffer, &request);
    buffer[header_size] = first_body_byte;
    if (result != OK) {
        audit(&request, result);
        send_status(conn, result);
    } else if (request.put) {
        size_t buffered = used - header_size;
        memmove(buffer, buffer + header_size, buffered);
        put_file(conn, &request, buffer, buffered, new_mode);
    } else {
        get_file(conn, &request);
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

typedef struct {
    queue_t* idle;
    queue_t* pending;
    mode_t new_mode;
} WorkerPool;

typedef struct {
    pthread_t thread;
    int conn;
} WorkerSlot;

static void* worker_main(void* context)
{
    WorkerPool* pool = context;
    for (;;) {
        void* item;
        queue_pop(pool->pending, &item);
        if (!item)
            return NULL;
        WorkerSlot* slot = item;
        handle_connection(slot->conn, pool->new_mode);
        close_connection(slot->conn);
        queue_push(pool->idle, slot);
    }
}

static void dispatch(Listener_Socket_t* listener, WorkerPool* pool)
{
    for (;;) {
        void* item;
        queue_pop(pool->idle, &item);
        WorkerSlot* slot = item;
        int conn;
        do {
            conn = ls_accept(listener);
        } while (conn < 0 && (errno == EINTR || errno == ECONNABORTED));
        if (conn < 0)
            return;
        slot->conn = conn;
        queue_push(pool->pending, slot);
    }
}

static void run_pool(Listener_Socket_t* listener, int count)
{
    mode_t mask = umask(0);
    umask(mask);
    WorkerPool pool = { .idle = queue_new(count), .pending = queue_new(count), .new_mode = 0666 & ~mask };
    WorkerSlot* slots = calloc((size_t)count, sizeof(*slots));
    if (slots && pool.idle && pool.pending) {
        int started = 0;
        for (; started < count; ++started) {
            if (pthread_create(&slots[started].thread, NULL, worker_main, &pool) != 0)
                break;
            queue_push(pool.idle, &slots[started]);
        }
        if (started == count)
            dispatch(listener, &pool);
        for (int i = 0; i < started; ++i)
            queue_push(pool.pending, NULL);
        for (int i = 0; i < started; ++i)
            pthread_join(slots[i].thread, NULL);
    }
    if (pool.idle)
        queue_delete(&pool.idle);
    if (pool.pending)
        queue_delete(&pool.pending);
    free(slots);
}

int main(int argc, char** argv)
{
    size_t threads = 4;
    opterr = 0;
    int option;
    while ((option = getopt(argc, argv, "t:")) != -1) {
        if (option != 't' || !decimal(optarg, &threads) || threads == 0
            || threads > INT_MAX) {
            char message[] = "Invalid Thread Count\n";
            write_n_bytes(STDERR_FILENO, message, sizeof(message) - 1);
            return EXIT_FAILURE;
        }
    }

    size_t port;
    Listener_Socket_t* listener = NULL;
    if (argc - optind == 1 && decimal(argv[optind], &port) && port > 0 && port <= 65535)
        listener = ls_new((int)port);
    if (!listener) {
        char message[] = "Invalid Port\n";
        write_n_bytes(STDERR_FILENO, message, sizeof(message) - 1);
        return EXIT_FAILURE;
    }

    signal(SIGPIPE, SIG_IGN);
    run_pool(listener, (int)threads);
    ls_delete(&listener);
    return EXIT_FAILURE;
}
