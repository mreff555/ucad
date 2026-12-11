#include "ucad.h"

#include <pthread.h>
#include <stdlib.h>
#include <unistd.h>

/* One-shot parallel_for. Not re-entrant. The caller helps, so workers is ncpu-1. */

typedef struct UcadSlice {
    void (*fn)(void *ctx, size_t begin, size_t end);
    void *ctx;
    size_t begin;
    size_t end;
} UcadSlice;

struct UcadJobs {
    pthread_t *threads;
    int nthreads;
    UcadSlice *queue;
    int cap;
    int head;
    int count;
    int quit;
    int outstanding;
    pthread_mutex_t mu;
    pthread_cond_t work;
    pthread_cond_t done;
};

static void *ucad_job_worker(void *arg)
{
    UcadJobs *jobs = arg;
    for (;;) {
        pthread_mutex_lock(&jobs->mu);
        while (!jobs->quit && jobs->count == 0) {
            pthread_cond_wait(&jobs->work, &jobs->mu);
        }
        if (jobs->quit && jobs->count == 0) {
            pthread_mutex_unlock(&jobs->mu);
            break;
        }
        UcadSlice slice = jobs->queue[jobs->head];
        jobs->head = (jobs->head + 1) % jobs->cap;
        jobs->count--;
        pthread_mutex_unlock(&jobs->mu);

        slice.fn(slice.ctx, slice.begin, slice.end);

        pthread_mutex_lock(&jobs->mu);
        jobs->outstanding--;
        if (jobs->outstanding == 0) {
            pthread_cond_signal(&jobs->done);
        }
        pthread_mutex_unlock(&jobs->mu);
    }
    return NULL;
}

UcadJobs *ucad_jobs_create(int workers)
{
    if (workers <= 0) {
        long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
        workers = ncpu > 1 ? (int)ncpu - 1 : 0;
    }
    UcadJobs *jobs = calloc(1, sizeof(*jobs));
    if (!jobs) {
        return NULL;
    }
    jobs->cap = 1024;
    jobs->queue = calloc((size_t)jobs->cap, sizeof(UcadSlice));
    if (!jobs->queue) {
        free(jobs);
        return NULL;
    }
    pthread_mutex_init(&jobs->mu, NULL);
    pthread_cond_init(&jobs->work, NULL);
    pthread_cond_init(&jobs->done, NULL);
    if (workers > 0) {
        jobs->threads = calloc((size_t)workers, sizeof(pthread_t));
        if (!jobs->threads) {
            free(jobs->queue);
            free(jobs);
            return NULL;
        }
        for (int i = 0; i < workers; i++) {
            if (pthread_create(&jobs->threads[i], NULL, ucad_job_worker, jobs) != 0) {
                workers = i;
                break;
            }
            jobs->nthreads++;
        }
    }
    return jobs;
}

void ucad_jobs_destroy(UcadJobs *jobs)
{
    if (!jobs) {
        return;
    }
    pthread_mutex_lock(&jobs->mu);
    jobs->quit = 1;
    pthread_cond_broadcast(&jobs->work);
    pthread_mutex_unlock(&jobs->mu);
    for (int i = 0; i < jobs->nthreads; i++) {
        pthread_join(jobs->threads[i], NULL);
    }
    pthread_mutex_destroy(&jobs->mu);
    pthread_cond_destroy(&jobs->work);
    pthread_cond_destroy(&jobs->done);
    free(jobs->threads);
    free(jobs->queue);
    free(jobs);
}

void ucad_jobs_parallel_for(UcadJobs *jobs, size_t count, size_t grain,
                            void (*fn)(void *ctx, size_t begin, size_t end), void *ctx)
{
    if (count == 0 || !fn) {
        return;
    }
    if (grain == 0) {
        grain = 1;
    }
    if (!jobs || jobs->nthreads == 0 || count <= grain) {
        fn(ctx, 0, count);
        return;
    }

    size_t slices = (count + grain - 1) / grain;
    if (slices > (size_t)jobs->cap) {
        grain = (count + (size_t)jobs->cap - 1) / (size_t)jobs->cap;
        slices = (count + grain - 1) / grain;
    }

    pthread_mutex_lock(&jobs->mu);
    jobs->outstanding = (int)slices;
    jobs->head = 0;
    jobs->count = 0;
    size_t begin = 0;
    for (size_t i = 0; i < slices; i++) {
        size_t end = begin + grain;
        if (end > count) {
            end = count;
        }
        jobs->queue[jobs->count].fn = fn;
        jobs->queue[jobs->count].ctx = ctx;
        jobs->queue[jobs->count].begin = begin;
        jobs->queue[jobs->count].end = end;
        jobs->count++;
        begin = end;
    }
    pthread_cond_broadcast(&jobs->work);

    while (jobs->count > 0) {
        UcadSlice slice = jobs->queue[jobs->head];
        jobs->head = (jobs->head + 1) % jobs->cap;
        jobs->count--;
        pthread_mutex_unlock(&jobs->mu);
        slice.fn(slice.ctx, slice.begin, slice.end);
        pthread_mutex_lock(&jobs->mu);
        jobs->outstanding--;
    }
    while (jobs->outstanding > 0) {
        pthread_cond_wait(&jobs->done, &jobs->mu);
    }
    pthread_mutex_unlock(&jobs->mu);
}
