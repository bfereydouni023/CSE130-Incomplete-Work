#include "queue.h"

#include <pthread.h>
#include <stdlib.h>

struct queue {
    pthread_mutex_t mutex;
    pthread_cond_t not_empty;
    pthread_cond_t not_full;
    size_t capacity;
    size_t count;
    size_t head;
    size_t tail;
    void* items[];
};

queue_t* queue_new(int size)
{
    if (size <= 0 || (size_t)size > (SIZE_MAX - sizeof(queue_t)) / sizeof(void*))
        return NULL;

    queue_t* q = malloc(sizeof(*q) + (size_t)size * sizeof(q->items[0]));
    if (!q)
        return NULL;

    q->capacity = (size_t)size;
    q->count = 0;
    q->head = 0;
    q->tail = 0;
    if (pthread_mutex_init(&q->mutex, NULL) != 0)
        goto free_queue;
    if (pthread_cond_init(&q->not_empty, NULL) != 0)
        goto destroy_mutex;
    if (pthread_cond_init(&q->not_full, NULL) != 0)
        goto destroy_not_empty;
    return q;

destroy_not_empty:
    pthread_cond_destroy(&q->not_empty);
destroy_mutex:
    pthread_mutex_destroy(&q->mutex);
free_queue:
    free(q);
    return NULL;
}

void queue_delete(queue_t** q)
{
    if (!q || !*q)
        return;

    pthread_cond_destroy(&(*q)->not_full);
    pthread_cond_destroy(&(*q)->not_empty);
    pthread_mutex_destroy(&(*q)->mutex);
    free(*q);
    *q = NULL;
}

bool queue_push(queue_t* q, void* elem)
{
    if (!q)
        return false;

    pthread_mutex_lock(&q->mutex);
    while (q->count == q->capacity)
        pthread_cond_wait(&q->not_full, &q->mutex);

    q->items[q->tail] = elem;
    q->tail = (q->tail + 1) % q->capacity;
    ++q->count;

    pthread_cond_signal(&q->not_empty);
    pthread_mutex_unlock(&q->mutex);
    return true;
}

bool queue_pop(queue_t* q, void** elem)
{
    if (!q)
        return false;

    pthread_mutex_lock(&q->mutex);
    while (q->count == 0)
        pthread_cond_wait(&q->not_empty, &q->mutex);

    if (elem)
        *elem = q->items[q->head];
    q->head = (q->head + 1) % q->capacity;
    --q->count;

    pthread_cond_signal(&q->not_full);
    pthread_mutex_unlock(&q->mutex);
    return true;
}
