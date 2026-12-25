/* The log file, DATA_DIR/log.txt. Each start of the app begins a new one. */
#pragma once

void JournalOpen(void);
void JournalClose(void);
void JournalFlush(void);
void Journal(const char *format, ...) __attribute__((format(printf, 1, 2)));
