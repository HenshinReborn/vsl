#include "journal.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>

#include "os.h"

static pthread_mutex_t Guard = PTHREAD_MUTEX_INITIALIZER;
static FILE *File;

void JournalOpen(void) {
    File = fopen(DATA_DIR "/log.txt", "w");
}

void JournalClose(void) {
    pthread_mutex_lock(&Guard);
    if (File != NULL) fclose(File);
    File = NULL;
    pthread_mutex_unlock(&Guard);
}

void JournalFlush(void) {
    pthread_mutex_lock(&Guard);
    if (File != NULL) fflush(File);
    pthread_mutex_unlock(&Guard);
}

void Journal(const char *format, ...) {
    const unsigned ms = (unsigned) OsMillis();
    va_list args;
    va_start(args, format);
    pthread_mutex_lock(&Guard);
    if (File != NULL) {
        fprintf(File, "%5u.%03u  ", ms / 1000, ms % 1000);
        vfprintf(File, format, args);
        fputc('\n', File);
    }
    pthread_mutex_unlock(&Guard);
    va_end(args);
}
