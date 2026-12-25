/*
 * Part of VSL. Fills in for a backend of ihslib (https://github.com/mariotaku/ihslib) and is
 * under the same licence: LGPL-3.0-or-later.
 *
 * Threads, with POSIX threads. ihslib relies on its locks being recursive, as SDL's are.
 */
#include "ihs_thread.h"

#include <assert.h>
#include <pthread.h>
#include <stdlib.h>

/* The console's default is small, and ihslib formats log lines on the stack */
#define STACK_SIZE (256 * 1024)

struct IHS_Thread {
    pthread_t handle;
    IHS_ThreadFunction *function;
    void *context;
};

struct IHS_Mutex {
    pthread_mutex_t handle;
};

struct IHS_Cond {
    pthread_cond_t handle;
};

static void *Run(void *argument) {
    IHS_Thread *thread = argument;
    thread->function(thread->context);
    return NULL;
}

IHS_Thread *IHS_ThreadCreate(IHS_ThreadFunction *function, const char *name, void *context) {
    (void) name;
    IHS_Thread *thread = malloc(sizeof(IHS_Thread));
    assert(thread != NULL);
    thread->function = function;
    thread->context = context;
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, STACK_SIZE);
    const int error = pthread_create(&thread->handle, &attributes, Run, thread);
    pthread_attr_destroy(&attributes);
    if (error != 0) {
        free(thread);
        return NULL;
    }
    return thread;
}

void IHS_ThreadJoin(IHS_Thread *thread) {
    if (thread == NULL) return;
    pthread_join(thread->handle, NULL);
    free(thread);
}

IHS_Mutex *IHS_MutexCreate() {
    IHS_Mutex *mutex = malloc(sizeof(IHS_Mutex));
    assert(mutex != NULL);
    pthread_mutexattr_t attributes;
    pthread_mutexattr_init(&attributes);
    pthread_mutexattr_settype(&attributes, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&mutex->handle, &attributes);
    pthread_mutexattr_destroy(&attributes);
    return mutex;
}

void IHS_MutexDestroy(IHS_Mutex *mutex) {
    pthread_mutex_destroy(&mutex->handle);
    free(mutex);
}

bool IHS_MutexLock(IHS_Mutex *mutex) {
    return pthread_mutex_lock(&mutex->handle) == 0;
}

bool IHS_MutexUnlock(IHS_Mutex *mutex) {
    return pthread_mutex_unlock(&mutex->handle) == 0;
}

IHS_Cond *IHS_CondCreate() {
    IHS_Cond *cond = malloc(sizeof(IHS_Cond));
    assert(cond != NULL);
    pthread_cond_init(&cond->handle, NULL);
    return cond;
}

void IHS_CondDestroy(IHS_Cond *cond) {
    pthread_cond_destroy(&cond->handle);
    free(cond);
}

void IHS_CondSignal(IHS_Cond *cond) {
    pthread_cond_signal(&cond->handle);
}

bool IHS_CondWait(IHS_Cond *cond, IHS_Mutex *mutex) {
    return pthread_cond_wait(&cond->handle, &mutex->handle) == 0;
}
