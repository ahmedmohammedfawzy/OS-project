#ifndef WORKER_IPC_H
#define WORKER_IPC_H

#include <stddef.h>

typedef unsigned char WorkerCommand;
enum { RUN_TICK = 1 };

typedef struct {
    int remaining;
    int finished;
} TickAck;

/* Returns 1 for a full packet, 0 for EOF before any bytes, or -1 on error. */
int worker_ipc_read(int fd, void *data, size_t length);
/* Writes one packet (no larger than PIPE_BUF). Returns 0 or -1 on error. */
int worker_ipc_write(int fd, const void *data, size_t length);

#endif
