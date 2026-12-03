#ifndef ARRIVAL_IPC_H
#define ARRIVAL_IPC_H

#include "workload.h"

typedef enum { ARRIVAL = 1, TICK_DONE, INPUT_DONE } ArrivalKind;

typedef struct {
    ArrivalKind kind;
    int tick;
    JobSpec job; /* Present only for ARRIVAL. */
} ArrivalMessage;

/* System V requires a leading long type. Only message counts as payload.
 * Send arrivals by ID, a TICK_DONE for each tick, then INPUT_DONE. */
typedef struct {
    long type;
    ArrivalMessage message;
} ArrivalPacket;

#endif
