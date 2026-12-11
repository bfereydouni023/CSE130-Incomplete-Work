#include "rwlock.h"

#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>

struct rwlock {
    pthread_mutex_t mutex;
    pthread_cond_t readers;
    pthread_cond_t writers;
    PRIORITY priority;
    uint32_t reader_quota;
    uint32_t remaining;
    size_t active_readers;
    size_t waiting_readers;
    size_t waiting_writers;
    bool active_writer;
};

rwlock_t* rwlock_new(PRIORITY p, uint32_t n)
{
    if (p != READERS && p != WRITERS && p != N_WAY)
        return NULL;

    rwlock_t* rw = calloc(1, sizeof(*rw));
    if (!rw)
        return NULL;

    rw->priority = p;
    rw->reader_quota = p == N_WAY ? n : 0;
    rw->remaining = rw->reader_quota;
    if (pthread_mutex_init(&rw->mutex, NULL) != 0)
        goto free_lock;
    if (pthread_cond_init(&rw->readers, NULL) != 0)
        goto destroy_mutex;
    if (pthread_cond_init(&rw->writers, NULL) != 0)
        goto destroy_readers;
    return rw;

destroy_readers:
    pthread_cond_destroy(&rw->readers);
destroy_mutex:
    pthread_mutex_destroy(&rw->mutex);
free_lock:
    free(rw);
    return NULL;
}

void rwlock_delete(rwlock_t** rw)
{
    if (!rw || !*rw)
        return;

    pthread_cond_destroy(&(*rw)->writers);
    pthread_cond_destroy(&(*rw)->readers);
    pthread_mutex_destroy(&(*rw)->mutex);
    free(*rw);
    *rw = NULL;
}

static bool readers_have_priority(const rwlock_t* rw)
{
    return rw->priority == READERS
        || (rw->priority == N_WAY && rw->remaining > 0);
}

static bool can_read(const rwlock_t* rw)
{
    return !rw->active_writer
        && (rw->waiting_writers == 0 || readers_have_priority(rw));
}

static bool can_write(const rwlock_t* rw)
{
    return !rw->active_writer && rw->active_readers == 0
        && (rw->waiting_readers == 0 || !readers_have_priority(rw));
}

// Called with the mutex held after a writer or the final reader leaves.
static void wake_waiters(rwlock_t* rw)
{
    if (rw->waiting_readers > 0 && can_read(rw))
        pthread_cond_broadcast(&rw->readers);
    else if (rw->waiting_writers > 0 && can_write(rw))
        pthread_cond_signal(&rw->writers);
}

void reader_lock(rwlock_t* rw)
{
    pthread_mutex_lock(&rw->mutex);
    ++rw->waiting_readers;
    while (!can_read(rw))
        pthread_cond_wait(&rw->readers, &rw->mutex);
    --rw->waiting_readers;
    ++rw->active_readers;
    // Count admissions even without contention. Readers may keep entering
    // after the quota is exhausted until a writer starts waiting.
    if (rw->remaining > 0)
        --rw->remaining;
    pthread_mutex_unlock(&rw->mutex);
}

void reader_unlock(rwlock_t* rw)
{
    pthread_mutex_lock(&rw->mutex);
    --rw->active_readers;
    if (rw->active_readers == 0)
        wake_waiters(rw);
    pthread_mutex_unlock(&rw->mutex);
}

void writer_lock(rwlock_t* rw)
{
    pthread_mutex_lock(&rw->mutex);
    ++rw->waiting_writers;
    while (!can_write(rw))
        pthread_cond_wait(&rw->writers, &rw->mutex);
    --rw->waiting_writers;
    rw->active_writer = true;
    pthread_mutex_unlock(&rw->mutex);
}

void writer_unlock(rwlock_t* rw)
{
    pthread_mutex_lock(&rw->mutex);
    rw->active_writer = false;
    rw->remaining = rw->reader_quota;
    wake_waiters(rw);
    pthread_mutex_unlock(&rw->mutex);
}
