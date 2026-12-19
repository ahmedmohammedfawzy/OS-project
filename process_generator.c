#include "headers.h"

int msgq_id = -1;
pid_t clk_pid = -1, sched_pid = -1;

void clearResources(int signum)
{
    if (msgq_id != -1)
        msgctl(msgq_id, IPC_RMID, NULL);
    if (clk_pid > 0)
        kill(clk_pid, SIGINT);
    if (sched_pid > 0)
        kill(sched_pid, SIGINT);
    if (shmaddr != NULL)
        destroyClk(false);
    exit(0);
}

int compareProcesses(const void *a, const void *b)
{
    const struct ProcessData *p1 = (const struct ProcessData *)a;
    const struct ProcessData *p2 = (const struct ProcessData *)b;
    if (p1->arrival != p2->arrival)
        return p1->arrival - p2->arrival;
    return p1->id - p2->id;
}

int main(int argc, char *argv[])
{
    signal(SIGINT, clearResources);

    const char *proc_file = (argc > 1) ? argv[1] : "processes.txt";
    const char *res_file = (argc > 2) ? argv[2] : "resources.txt";

    // 1. Read processes.txt
    FILE *f = fopen(proc_file, "r");
    if (!f)
    {
        perror("Failed to open processes file");
        return 1;
    }

    struct ProcessData *procs = NULL;
    int count = 0, cap = 0;
    char line[256];
    while (fgets(line, sizeof(line), f))
    {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r')
            continue;
        struct ProcessData p;
        if (sscanf(line, "%d %d %d %d", &p.id, &p.arrival, &p.runtime, &p.priority) == 4)
        {
            if (count == cap)
            {
                cap = cap ? cap * 2 : 16;
                procs = realloc(procs, cap * sizeof(struct ProcessData));
            }
            procs[count++] = p;
        }
    }
    fclose(f);

    // Ensure simultaneous arrivals are in ID order
    if (count > 1)
        qsort(procs, count, sizeof(struct ProcessData), compareProcesses);

    // 2. Ask user for algorithm and parameters
    int algo = 0, quantum = 0, cs_time = 1;
    printf("Choose scheduling algorithm (1: SJF, 2: RR, 3: HPF, 4: HPF with Aging): ");
    fflush(stdout);
    if (fgets(line, sizeof(line), stdin))
        algo = atoi(line);

    if (algo == ALGO_RR)
    {
        printf("Enter RR quantum: ");
        fflush(stdout);
        if (fgets(line, sizeof(line), stdin))
            quantum = atoi(line);

        printf("Enter context-switch time (default 1): ");
        fflush(stdout);
        if (fgets(line, sizeof(line), stdin) && line[0] != '\n' && line[0] != '\r')
            cs_time = atoi(line);
    }

    // 3. Create message queue, clock, and scheduler
    msgq_id = msgget(IPC_PRIVATE, IPC_CREAT | 0666);

    clk_pid = fork();
    if (clk_pid == 0)
    {
        execl("./clk.out", "./clk.out", NULL);
        perror("Failed to run clk.out");
        exit(1);
    }

    // Give clk.out a brief moment to create shared memory, then attach
    usleep(50000);
    initClk();

    char msgq_arg[32], algo_arg[32], q_arg[32], cs_arg[32];
    sprintf(msgq_arg, "%d", msgq_id);
    sprintf(algo_arg, "%d", algo);
    sprintf(q_arg, "%d", quantum);
    sprintf(cs_arg, "%d", cs_time);

    sched_pid = fork();
    if (sched_pid == 0)
    {
        execl("./scheduler.out", "./scheduler.out", msgq_arg, algo_arg, q_arg, cs_arg, res_file, NULL);
        perror("Failed to run scheduler.out");
        exit(1);
    }

    // 4. Send processes to scheduler at their arrival times
    int sent = 0;
    struct MsgBuff msg;
    for (int tick = 1; sent < count; tick++)
    {
        while (getClk() < tick)
            usleep(5000);

        while (sent < count && procs[sent].arrival == tick)
        {
            msg.mtype = MSG_ARRIVAL;
            msg.process = procs[sent++];
            msgsnd(msgq_id, &msg, sizeof(msg.process), 0);
        }

        msg.mtype = MSG_TICK_DONE;
        msgsnd(msgq_id, &msg, sizeof(msg.process), 0);
    }

    msg.mtype = MSG_ALL_DONE;
    msgsnd(msgq_id, &msg, sizeof(msg.process), 0);

    // 5. Wait for scheduler to finish, then clean up IPC and clock
    waitpid(sched_pid, NULL, 0);

    msgctl(msgq_id, IPC_RMID, NULL);
    free(procs);

    kill(clk_pid, SIGINT);
    waitpid(clk_pid, NULL, 0);
    destroyClk(false);
    return 0;
}
