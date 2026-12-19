#include "headers.h"

int remainingtime;

int main(int argc, char *argv[])
{
    initClk();
    remainingtime = atoi(argv[1]);

    // Block SIGUSR1 so sigwait catches each tick sent by the scheduler
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGUSR1);
    sigprocmask(SIG_BLOCK, &set, NULL);

    int sig;
    while (remainingtime > 0)
    {
        sigwait(&set, &sig);
        remainingtime--;
        kill(getppid(), SIGUSR2);
    }

    destroyClk(false);
    return 0;
}
