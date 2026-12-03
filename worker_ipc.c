#include "worker_ipc.h"

#include <errno.h>
#include <unistd.h>

/* Read one complete packet, allowing clean EOF between packets. */
int worker_ipc_read(int fd, void *data, size_t length)
{
    unsigned char *bytes = data;
    size_t received = 0;
    while (received < length)
    {
        ssize_t count = read(fd, bytes + received, length - received);
        if (count == 0)
        {
            if (received == 0)
                return 0;
            errno = EPROTO;
            return -1;
        }
        if (count > 0)
            received += (size_t)count;
        else if (errno != EINTR)
            return -1;
    }
    return 1;
}

/* Write one packet atomically; the protocol keeps packets within PIPE_BUF. */
int worker_ipc_write(int fd, const void *data, size_t length)
{
    ssize_t count;
    do {
        count = write(fd, data, length);
    } while (count == -1 && errno == EINTR);
    if (count == (ssize_t)length)
        return 0;
    if (count >= 0)
        errno = EIO;
    return -1;
}
