#include "worker_ipc.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

/* Parse a file descriptor or runtime from the worker's launch arguments. */
static int parse_nonnegative(const char *text)
{
    char *end;
    errno = 0;
    long value = strtol(text, &end, 10);
    if (errno || end == text || *end != '\0' || value < 0 || value > INT_MAX)
        return -1;
    return (int)value;
}

/* Count down the runtime one command at a time and acknowledge each tick. */
static int worker_serve(int command_fd, int reply_fd, int runtime)
{
    for (int remaining = runtime; remaining > 0; )
    {
        WorkerCommand command;
        int status = worker_ipc_read(command_fd, &command, sizeof command);
        if (status <= 0)
            return status;
        if (command != RUN_TICK)
        {
            errno = EPROTO;
            return -1;
        }
        --remaining;
        TickAck ack = { .remaining = remaining, .finished = remaining == 0 };
        if (worker_ipc_write(reply_fd, &ack, sizeof ack) == -1)
            return -1;
    }
    return 0;
}

/* Read the inherited pipe descriptors and run the worker. */
int main(int argc, char *argv[])
{
    if (argc != 4)
    {
        fprintf(stderr, "Usage: %s command_fd reply_fd runtime\n", argv[0]);
        return EXIT_FAILURE;
    }

    int command_fd = parse_nonnegative(argv[1]);
    int reply_fd = parse_nonnegative(argv[2]);
    int runtime = parse_nonnegative(argv[3]);
    if (command_fd < 0 || reply_fd < 0 || runtime <= 0)
    {
        fprintf(stderr, "Invalid worker descriptors or runtime\n");
        return EXIT_FAILURE;
    }
    if (worker_serve(command_fd, reply_fd, runtime) == -1)
    {
        perror("Worker tick protocol");
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
