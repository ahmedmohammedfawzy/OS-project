#ifndef HEADERS_H
#define HEADERS_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/sem.h>
#include <sys/msg.h>
#include <sys/wait.h>
#include <unistd.h>
#include <signal.h>

#include <stdbool.h>

#define SHKEY 300

#define ALGO_SJF 1
#define ALGO_RR 2
#define ALGO_HPF 3
#define ALGO_HPF_AGING 4

#define MSG_ARRIVAL 1
#define MSG_TICK_DONE 2
#define MSG_ALL_DONE 3

struct ProcessData
{
    int id;
    int arrival;
    int runtime;
    int priority;
};

struct MsgBuff
{
    long mtype;
    struct ProcessData process;
};

// Clock shared memory pointer (provided starter code)
volatile int *shmaddr;

int getClk()
{
    return *shmaddr;
}

void initClk()
{
    int shmid = shmget(SHKEY, 4, 0444);
    while (shmid == -1)
    {
        printf("Wait! The clock not initialized yet!\n");
        sleep(1);
        shmid = shmget(SHKEY, 4, 0444);
    }
    shmaddr = (int *)shmat(shmid, (void *)0, 0);
}

void destroyClk(bool terminateAll)
{
    shmdt((void *)shmaddr);
    if (terminateAll)
    {
        killpg(getpgrp(), SIGINT);
    }
}

#endif
