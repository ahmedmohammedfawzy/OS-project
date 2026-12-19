#include "headers.h"
#include <math.h>

typedef struct PCB
{
    int id;
    int arrival;
    int runtime;
    int priority;
    int remaining;
    int ready_since;
    int held_res;
    int waiting_res;
    pid_t pid;
    struct PCB *next;
} PCB;

typedef struct
{
    PCB *head;
    PCB *tail;
} Queue;

typedef struct
{
    char name[32];
    PCB *owner;
} Resource;

typedef struct
{
    int proc_id;
    int res_idx;
    int capture;
    int release;
} ResourceReq;

// Scheduler state
Queue ready = {NULL, NULL};
Queue blocked = {NULL, NULL};
PCB *running = NULL;

Resource *resources = NULL;
int res_count = 0;
ResourceReq *reqs = NULL;
int req_count = 0;

// Logging and metrics
FILE *log_file = NULL;
FILE *perf_file = NULL;
double *wtas = NULL;
int wta_count = 0, wta_cap = 0;
int total_runtime = 0, total_wait = 0, last_finish = 0;

void enqueue(Queue *q, PCB *p)
{
    p->next = NULL;
    if (q->tail)
        q->tail->next = p;
    else
        q->head = p;
    q->tail = p;
}

PCB *remove_after(Queue *q, PCB *prev)
{
    PCB *p = prev ? prev->next : q->head;
    if (prev)
        prev->next = p->next;
    else
        q->head = p->next;
    if (!p->next)
        q->tail = prev;
    p->next = NULL;
    return p;
}

int find_or_add_resource(const char *name)
{
    for (int i = 0; i < res_count; i++)
        if (strcmp(resources[i].name, name) == 0)
            return i;

    resources = realloc(resources, (res_count + 1) * sizeof(Resource));
    strcpy(resources[res_count].name, name);
    resources[res_count].owner = NULL;
    return res_count++;
}

void load_resources(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return;

    char line[256], name[32];
    int pid, cap, rel;
    while (fgets(line, sizeof(line), f))
    {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r')
            continue;
        if (sscanf(line, "%d %31s %d %d", &pid, name, &cap, &rel) == 4)
        {
            reqs = realloc(reqs, (req_count + 1) * sizeof(ResourceReq));
            reqs[req_count].proc_id = pid;
            reqs[req_count].res_idx = find_or_add_resource(name);
            reqs[req_count].capture = cap;
            reqs[req_count].release = rel;
            req_count++;
        }
    }
    fclose(f);
}

// Effective priority of a process considering priority inheritance
int inherited_priority(PCB *p)
{
    int best = p->priority;
    if (p->held_res != -1)
    {
        for (PCB *b = blocked.head; b != NULL; b = b->next)
            if (b->waiting_res == p->held_res && b->priority < best)
                best = b->priority;
    }
    return best;
}

// Effective priority of a ready process (adds aging for Algorithm 4)
int ready_priority(PCB *p, int tick, int algo)
{
    int prio = inherited_priority(p);
    if (algo == ALGO_HPF_AGING)
    {
        int w = tick - p->ready_since;
        if (w >= 20)
        {
            int aged = p->priority - ((w - 20) / 5 + 1);
            if (aged < 0)
                aged = 0;
            if (aged < prio)
                prio = aged;
        }
    }
    return prio;
}

// Return 1 if ready process 'a' should be chosen before 'b'
int is_better(PCB *a, PCB *b, int algo, int tick)
{
    if (algo == ALGO_SJF)
    {
        if (a->runtime != b->runtime)
            return a->runtime < b->runtime;
        if (a->arrival != b->arrival)
            return a->arrival < b->arrival;
        return a->id < b->id;
    }
    // HPF and HPF with Aging
    int pa = ready_priority(a, tick, algo);
    int pb = ready_priority(b, tick, algo);
    if (pa != pb)
        return pa < pb;
    return a->id < b->id;
}

// Find the node before the best ready process (NULL means head is best)
PCB *find_best_prev(int algo, int tick)
{
    if (algo == ALGO_RR)
        return NULL;

    PCB *best = ready.head;
    PCB *best_prev = NULL;
    for (PCB *prev = ready.head; prev->next != NULL; prev = prev->next)
    {
        if (is_better(prev->next, best, algo, tick))
        {
            best = prev->next;
            best_prev = prev;
        }
    }
    return best_prev;
}

void log_event(int tick, PCB *p, const char *state)
{
    int ta = tick - p->arrival;
    int wait = ta - (p->runtime - p->remaining);
    fprintf(log_file, "At time %d process %d %s arr %d total %d remain %d wait %d",
            tick, p->id, state, p->arrival, p->runtime, p->remaining, wait);

    if (p->remaining == 0)
    {
        double wta = (double)ta / p->runtime;
        fprintf(log_file, " TA %d WTA %.2f", ta, wta);

        if (wta_count == wta_cap)
        {
            wta_cap = wta_cap ? wta_cap * 2 : 16;
            wtas = realloc(wtas, wta_cap * sizeof(double));
        }
        wtas[wta_count++] = wta;
        total_runtime += p->runtime;
        total_wait += wait;
        last_finish = tick;
    }
    fprintf(log_file, "\n");
}

void write_perf()
{
    int util = wta_count ? (100 * total_runtime) / last_finish : 0;
    int avg_wait = wta_count ? total_wait / wta_count : 0;

    double avg_wta = 0.0, std_wta = 0.0;
    if (wta_count > 0)
    {
        for (int i = 0; i < wta_count; i++)
            avg_wta += wtas[i];
        avg_wta /= wta_count;

        double sum_sq = 0.0;
        for (int i = 0; i < wta_count; i++)
        {
            double diff = wtas[i] - avg_wta;
            sum_sq += diff * diff;
        }
        std_wta = sqrt(sum_sq / wta_count);
    }

    fprintf(perf_file, "CPU utilization = %d%%\n", util);
    fprintf(perf_file, "Avg WTA = %.2f\n", avg_wta);
    fprintf(perf_file, "Avg Waiting = %d\n", avg_wait);
    fprintf(perf_file, "Std WTA = %.2f\n", std_wta);
}

void stop_running(int tick, Queue *dest)
{
    kill(running->pid, SIGSTOP);
    waitpid(running->pid, NULL, WUNTRACED);
    log_event(tick, running, "stopped");

    if (dest == &ready)
        running->ready_since = tick;
    enqueue(dest, running);
    running = NULL;
}

void dispatch_next(int tick, int algo)
{
    PCB *p = remove_after(&ready, find_best_prev(algo, tick));
    p->ready_since = 0;
    running = p;

    if (p->pid == 0)
    {
        char rt_arg[32];
        sprintf(rt_arg, "%d", p->runtime);
        p->pid = fork();
        if (p->pid == 0)
        {
            execl("./process.out", "./process.out", rt_arg, NULL);
            perror("Failed to run process.out");
            exit(1);
        }
        log_event(tick, p, "started");
    }
    else
    {
        kill(p->pid, SIGCONT);
        log_event(tick, p, "resumed");
    }
}

void handle_resources(int tick)
{
    int executed = running->runtime - running->remaining;

    // 1. Release resource first if release time reached
    if (running->held_res != -1)
    {
        int r = running->held_res;
        for (int i = 0; i < req_count; i++)
        {
            if (reqs[i].proc_id == running->id && reqs[i].res_idx == r && reqs[i].release == executed)
            {
                running->held_res = -1;
                resources[r].owner = NULL;

                // Transfer directly to highest-priority blocked waiter (tie-break: smaller ID)
                PCB *best = NULL, *best_prev = NULL, *prev = NULL;
                for (PCB *b = blocked.head; b != NULL; prev = b, b = b->next)
                {
                    if (b->waiting_res == r)
                    {
                        if (!best || b->priority < best->priority ||
                            (b->priority == best->priority && b->id < best->id))
                        {
                            best = b;
                            best_prev = prev;
                        }
                    }
                }
                if (best)
                {
                    remove_after(&blocked, best_prev);
                    best->waiting_res = -1;
                    best->held_res = r;
                    resources[r].owner = best;
                    best->ready_since = tick;
                    enqueue(&ready, best);
                }
                break;
            }
        }
    }

    // 2. Capture resource if capture time reached (only if process isn't finishing)
    if (running->remaining > 0)
    {
        for (int i = 0; i < req_count; i++)
        {
            if (reqs[i].proc_id == running->id && reqs[i].capture == executed)
            {
                int r = reqs[i].res_idx;
                if (resources[r].owner == NULL)
                {
                    resources[r].owner = running;
                    running->held_res = r;
                }
                else
                {
                    running->waiting_res = r;
                    stop_running(tick, &blocked);
                }
                break;
            }
        }
    }
}

int main(int argc, char *argv[])
{
    int msgq_id = atoi(argv[1]);
    int algo = atoi(argv[2]);
    int quantum = atoi(argv[3]);
    int cs_time = atoi(argv[4]);
    const char *res_file = argv[5];

    int use_hpf = (algo == ALGO_HPF || algo == ALGO_HPF_AGING);
    if (use_hpf)
        load_resources(res_file);

    // Block SIGUSR1 (inherited by child processes) and SIGUSR2 (used for tick acks)
    sigset_t sig_usr1, sig_usr2;
    sigemptyset(&sig_usr1);
    sigaddset(&sig_usr1, SIGUSR1);
    sigemptyset(&sig_usr2);
    sigaddset(&sig_usr2, SIGUSR2);
    sigprocmask(SIG_BLOCK, &sig_usr1, NULL);
    sigprocmask(SIG_BLOCK, &sig_usr2, NULL);

    initClk();
    log_file = fopen("scheduler.log", "w");
    perf_file = fopen("scheduler.perf", "w");

    int slice = 0, dispatch_at = 0, all_done = 0, sig;

    for (int tick = 1; ; tick++)
    {
        while (getClk() < tick)
            usleep(5000);

        int was_running = (running != NULL);

        // 1. Account for the CPU second [tick-1, tick)
        if (running != NULL)
        {
            kill(running->pid, SIGUSR1);
            sigwait(&sig_usr2, &sig);
            running->remaining--;
            slice++;

            if (use_hpf)
                handle_resources(tick);

            if (running != NULL && running->remaining == 0)
            {
                waitpid(running->pid, NULL, 0);
                log_event(tick, running, "finished");
                free(running);
                running = NULL;
            }
        }

        // 2. Receive all arrivals for this tick
        while (!all_done)
        {
            struct MsgBuff msg;
            msgrcv(msgq_id, &msg, sizeof(msg.process), 0, 0);
            if (msg.mtype == MSG_ALL_DONE)
            {
                all_done = 1;
                break;
            }
            if (msg.mtype == MSG_TICK_DONE)
                break;

            PCB *p = calloc(1, sizeof(PCB));
            p->id = msg.process.id;
            p->arrival = msg.process.arrival;
            p->runtime = msg.process.runtime;
            p->priority = msg.process.priority;
            p->remaining = msg.process.runtime;
            p->held_res = -1;
            p->waiting_res = -1;
            p->ready_since = tick;
            enqueue(&ready, p);
        }

        // 3. RR quantum expiry or HPF preemption
        if (running != NULL)
        {
            if (algo == ALGO_RR && slice == quantum)
            {
                slice = 0;
                if (ready.head != NULL)
                    stop_running(tick, &ready);
            }
            else if (use_hpf && ready.head != NULL)
            {
                PCB *prev = find_best_prev(algo, tick);
                PCB *best = prev ? prev->next : ready.head;
                if (ready_priority(best, tick, algo) < inherited_priority(running))
                    stop_running(tick, &ready);
            }
        }

        // 4. Context switch and dispatch
        if (running == NULL && ready.head != NULL)
        {
            if (was_running)
                dispatch_at = tick + cs_time;
            if (tick >= dispatch_at)
            {
                dispatch_next(tick, algo);
                slice = 0;
            }
        }

        // 5. Finish once all arrivals are received and no processes remain
        if (all_done && running == NULL && ready.head == NULL && blocked.head == NULL)
            break;
    }

    write_perf();
    fclose(log_file);
    fclose(perf_file);
    free(wtas);
    free(resources);
    free(reqs);

    destroyClk(false);
    return 0;
}
