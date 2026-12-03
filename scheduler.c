#define _GNU_SOURCE
#include "arrival_ipc.h"
#include "headers.h"
#include "hpf.h"
#include "scheduler_config.h"
#include "worker_ipc.h"
#include "workload.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <string.h>
#include <time.h>

typedef struct {
    pid_t pid;
    int command_fd;
    int reply_fd;
} Worker;

/* Queue membership encodes a PCB's state. A ready job with no PID has
 * never run. Finished PCBs are reclaimed after the child's final ACK. */
typedef struct PCB {
    JobSpec job;
    Worker worker;
    int remaining;
    int ready_since;
    struct PCB *next;
} PCB;

typedef struct {
    PCB *head, *tail;
} Queue;

typedef struct {
    FILE *log, *perf;
    long long busy, total_wait;
    int finished, last_finish;
    double mean, m2;
} Report;

typedef struct {
    Queue ready, blocked;
    PCB *running;
    HpfState *hpf;
    Report report;
    int algorithm, quantum, delay, slice, tick, queue, input_done;
    long long dispatch_at;
} Scheduler;

/* Report inconsistent worker or generator data through errno. */
static int protocol_error(void)
{
    errno = EPROTO;
    return -1;
}

/* Add a PCB to the tail of a linked queue. */
static void append(Queue *queue, PCB *p)
{
    p->next = NULL;
    if (queue->tail)
        queue->tail->next = p;
    else
        queue->head = p;
    queue->tail = p;
}

/* Enqueue a ready job and start a fresh aging interval. */
static void make_ready(Scheduler *s, PCB *p)
{
    p->ready_since = s->tick;
    append(&s->ready, p);
}

/* Unlink the node after prev, or the head if prev is NULL. */
static PCB *remove_after(Queue *queue, PCB *prev)
{
    PCB *p = prev ? prev->next : queue->head;
    if (prev)
        prev->next = p->next;
    else
        queue->head = p->next;
    if (!p->next)
        queue->tail = prev;
    p->next = NULL;
    return p;
}

/* Use the better of inherited priority and the ready-time aging boost. */
static int ready_priority(const Scheduler *s, const PCB *p)
{
    int priority = hpf_effective_priority(s->hpf, p->job.id);
    if (s->algorithm != ALGORITHM_HPF_AGING)
        return priority;

    /* Switch time counts automatically while the job stays in Ready. */
    int waited = s->tick - p->ready_since;
    if (waited < 20)
        return priority;
    int aged = p->job.priority - (1 + (waited - 20) / 5);
    if (aged < 0)
        aged = 0;
    return aged < priority ? aged : priority;
}

/* Compare two ready jobs under SJF or HPF. RR uses queue order. */
static int preferred(const Scheduler *s, const PCB *a, const PCB *b)
{
    if (s->hpf) {
        int pa = ready_priority(s, a);
        int pb = ready_priority(s, b);
        return pa == pb ? a->job.id < b->job.id : pa < pb;
    }
    if (a->job.runtime != b->job.runtime)
        return a->job.runtime < b->job.runtime;
    if (a->job.arrival != b->job.arrival)
        return a->job.arrival < b->job.arrival;
    return a->job.id < b->job.id;
}

/* Find the node before the next job to dispatch; NULL means the head. */
static PCB *best_predecessor(const Scheduler *s)
{
    PCB *best = s->ready.head, *prev_best = NULL;
    if (s->algorithm != ALGORITHM_RR)
        for (PCB *prev = best; prev->next; prev = prev->next)
            if (preferred(s, prev->next, best)) {
                best = prev->next;
                prev_best = prev;
            }
    return prev_best;
}

/* Write a job event and update the performance totals when the job finishes. */
static int log_event(Report *r, int t, const PCB *p, const char *state)
{
    int ta = t - p->job.arrival;
    int wait = ta - (p->job.runtime - p->remaining);
    if (fprintf(r->log, "At time %d process %d %s arr %d total %d remain %d wait %d",
                t, p->job.id, state, p->job.arrival, p->job.runtime, p->remaining, wait) < 0)
        return -1;
    if (p->remaining == 0) {
        double wta = (double)ta / p->job.runtime;
        if (fprintf(r->log, " TA %d WTA %.2f", ta, wta) < 0)
            return -1;
        ++r->finished;
        r->last_finish = t;
        r->busy += p->job.runtime;
        r->total_wait += wait;
        /* Update mean and variance without storing per-job WTA values. */
        double delta = wta - r->mean;
        r->mean += delta / r->finished;
        r->m2 += delta * (wta - r->mean);
    }
    return fputc('\n', r->log) == EOF ? -1 : 0;
}

/* Write the final utilization, waiting time, and WTA statistics. */
static int write_perf(Report *r)
{
    long long utilization = r->finished ? 100 * r->busy / r->last_finish : 0;
    long long wait = r->finished ? r->total_wait / r->finished : 0;
    double deviation = r->finished ? sqrt(r->m2 / r->finished) : 0;
    return fprintf(r->perf, "CPU utilization = %lld%%\nAvg WTA = %.2f\n"
                   "Avg Waiting = %lld\nStd WTA = %.2f\n",
                   utilization, r->mean, wait, deviation) < 0 ? -1 : 0;
}

/* Wait for the requested child status, retrying if a signal interrupts the wait. */
static int wait_child(pid_t pid, int *status, int options)
{
    pid_t result;
    do {
        result = waitpid(pid, status, options);
    } while (result < 0 && errno == EINTR);
    return result < 0 ? -1 : 0;
}

/* Start a worker with its command and reply pipes and check that exec succeeded. */
static int worker_start(Worker *worker, int runtime)
{
    if (runtime < 1) {
        errno = EINVAL;
        return -1;
    }

    enum { COMMAND, REPLY, EXEC_STATUS, PIPE_COUNT };
    int pipes[PIPE_COUNT][2] = {{-1, -1}, {-1, -1}, {-1, -1}};
    /* Keep new workers from inheriting open pipes for other jobs. */
    for (int i = 0; i < PIPE_COUNT; ++i)
        if (pipe2(pipes[i], O_CLOEXEC) == -1)
            goto fail;

    char command_arg[32], reply_arg[32], runtime_arg[32];
    snprintf(command_arg, sizeof command_arg, "%d", pipes[COMMAND][0]);
    snprintf(reply_arg, sizeof reply_arg, "%d", pipes[REPLY][1]);
    snprintf(runtime_arg, sizeof runtime_arg, "%d", runtime);

    pid_t pid = fork();
    if (pid == -1)
        goto fail;
    if (pid == 0) {
        if (fcntl(pipes[COMMAND][0], F_SETFD, 0) != -1 &&
            fcntl(pipes[REPLY][1], F_SETFD, 0) != -1)
            execl("./process.out", "./process.out", command_arg, reply_arg, runtime_arg, (char *)NULL);
        int error = errno;
        worker_ipc_write(pipes[EXEC_STATUS][1], &error, sizeof error);
        _exit(127);
    }

    close(pipes[COMMAND][0]);
    pipes[COMMAND][0] = -1;
    close(pipes[REPLY][1]);
    pipes[REPLY][1] = -1;
    close(pipes[EXEC_STATUS][1]);
    pipes[EXEC_STATUS][1] = -1;

    /* Successful exec closes the status pipe without sending anything. */
    int child_error;
    int status = worker_ipc_read(pipes[EXEC_STATUS][0], &child_error, sizeof child_error);
    if (status != 0) {
        int error = status == 1 ? child_error : errno;
        if (status == -1)
            kill(pid, SIGKILL);
        wait_child(pid, NULL, 0);
        errno = error;
        goto fail;
    }

    close(pipes[EXEC_STATUS][0]);
    *worker = (Worker){ .pid = pid, .command_fd = pipes[COMMAND][1], .reply_fd = pipes[REPLY][0] };
    return 0;

fail: {
        int error = errno;
        for (int i = 0; i < PIPE_COUNT; ++i)
            for (int end = 0; end < 2; ++end)
                if (pipes[i][end] >= 0)
                    close(pipes[i][end]);
        errno = error;
        return -1;
    }
}

/* Send one CPU tick and wait for the worker to acknowledge it. */
static int worker_tick(const Worker *worker, TickAck *ack)
{
    WorkerCommand command = RUN_TICK;
    if (worker_ipc_write(worker->command_fd, &command, sizeof command) == -1)
        return -1;
    int status = worker_ipc_read(worker->reply_fd, ack, sizeof *ack);
    if (status == 0)
        errno = EPIPE;
    return status == 1 ? 0 : -1;
}

/* Close the scheduler's pipe endpoints; the caller still reaps the worker. */
static void worker_close(Worker *worker)
{
    if (worker->command_fd >= 0)
        close(worker->command_fd);
    if (worker->reply_fd >= 0)
        close(worker->reply_fd);
    worker->command_fd = worker->reply_fd = -1;
}

/* Wait for the worker to stop before moving its PCB to Ready or Blocked. */
static int suspend_job(Scheduler *s, Queue *destination)
{
    PCB *p = s->running;
    int status;
    if (kill(p->worker.pid, SIGSTOP) || wait_child(p->worker.pid, &status, WUNTRACED))
        return -1;
    if (!WIFSTOPPED(status))
        return protocol_error();
    if (log_event(&s->report, s->tick, p, "stopped"))
        return -1;
    if (destination == &s->ready)
        make_ready(s, p);
    else
        append(destination, p);
    s->running = NULL;
    return 0;
}

/* Record one CPU interval, apply resource events, and reap a finished worker. */
static int account_interval(Scheduler *s)
{
    PCB *p = s->running;
    TickAck ack;
    if (worker_tick(&p->worker, &ack))
        return -1;
    if (ack.remaining != p->remaining - 1 || ack.finished != (ack.remaining == 0))
        return protocol_error();
    p->remaining = ack.remaining;
    ++s->slice;
    /* A job can release a resource on the same tick it finishes. */
    if (s->hpf) {
        HpfEvents events = hpf_on_cpu_tick(s->hpf, p->job.id, p->job.runtime - p->remaining);
        if (events.waiter_readied) {
            PCB *prev = NULL, *w = s->blocked.head;
            while (w && w->job.id != events.ready_job_id) {
                prev = w;
                w = w->next;
            }
            if (!w)
                return protocol_error();
            make_ready(s, remove_after(&s->blocked, prev));
        }
        if (events.running_blocked)
            return ack.finished ? protocol_error() : suspend_job(s, &s->blocked);
    }
    if (ack.finished) {
        int status;
        worker_close(&p->worker);
        if (wait_child(p->worker.pid, &status, 0))
            return -1;
        p->worker.pid = 0;
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
            return protocol_error();
        if (log_event(&s->report, s->tick, p, "finished"))
            return -1;
        free(p);
        s->running = NULL;
    }
    return 0;
}

/* Read the next packet from the queue and validate its length and kind. */
static int arrival_receive(int queue, ArrivalMessage *message)
{
    ArrivalPacket packet;
    ssize_t size = msgrcv(queue, &packet, sizeof packet.message, 0, 0);
    if (size == -1)
        return -1;
    if ((size_t)size != sizeof packet.message || packet.message.kind < ARRIVAL ||
        packet.message.kind > INPUT_DONE)
        return protocol_error();
    *message = packet.message;
    return 0;
}

/* Admit jobs until the generator finishes this tick's batch or runs out of input. */
static int receive_batch(Scheduler *s)
{
    while (!s->input_done) {
        ArrivalMessage msg;
        if (arrival_receive(s->queue, &msg)) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (msg.kind == INPUT_DONE) {
            s->input_done = 1;
            break;
        }
        if (msg.tick != s->tick)
            return protocol_error();
        if (msg.kind == TICK_DONE)
            break;
        if (msg.job.arrival != s->tick || msg.job.runtime <= 0)
            return protocol_error();
        PCB *p = calloc(1, sizeof *p);
        if (!p)
            return -1;
        p->job = msg.job;
        p->remaining = msg.job.runtime;
        make_ready(s, p);
        if (s->hpf && hpf_add_job(s->hpf, &p->job))
            return -1;
    }
    return 0;
}

/* Check RR quantum expiry or HPF preemption after admitting arrivals. */
static int should_stop(Scheduler *s)
{
    if (s->algorithm == ALGORITHM_RR && s->slice == s->quantum) {
        /* A lone runner starts a fresh quantum without stopping. */
        s->slice = 0;
        return s->ready.head != NULL;
    }
    if (s->hpf && s->ready.head) {
        PCB *prev = best_predecessor(s);
        PCB *best = prev ? prev->next : s->ready.head;
        return ready_priority(s, best) <
               hpf_effective_priority(s->hpf, s->running->job.id);
    }
    return 0;
}

/* Select a ready job and start its worker or resume the existing one. */
static int dispatch(Scheduler *s)
{
    PCB *p = remove_after(&s->ready, best_predecessor(s));
    p->ready_since = 0;
    s->running = p;
    s->slice = 0;
    int resume = p->worker.pid > 0;
    if (resume) {
        if (kill(p->worker.pid, SIGCONT))
            return -1;
    } else if (worker_start(&p->worker, p->job.runtime)) {
        return -1;
    }
    return log_event(&s->report, s->tick, p, resume ? "resumed" : "started");
}

/* Run the clock-driven scheduling loop until every job has completed. */
static int simulate(Scheduler *s)
{
    for (s->tick = 1; ; ++s->tick) {
        while (*(volatile int *)shmaddr < s->tick)
            nanosleep(&(struct timespec){ .tv_nsec = 1000000 }, NULL);
        /* First settle [tick-1, tick), then admit this tick's whole batch.
         * Only now may an expired RR job go to the back of the queue. */
        int was_running = s->running != NULL;
        if (was_running && account_interval(s))
            return -1;
        if (receive_batch(s))
            return -1;
        if (s->running && should_stop(s) && suspend_job(s, &s->ready))
            return -1;
        if (!s->running && s->ready.head) {
            /* Charge once on departure. Select at the end of the delay
             * so arrivals throughout the switch participate in dispatch. */
            if (was_running)
                s->dispatch_at = (long long)s->tick + s->delay;
            if (s->tick >= s->dispatch_at && dispatch(s))
                return -1;
        }
        if (s->input_done && !s->running && !s->ready.head)
            return s->blocked.head ? protocol_error() : write_perf(&s->report);
        if (s->tick == INT_MAX) {
            errno = EOVERFLOW;
            return -1;
        }
    }
}

/* Release PCBs and reap any workers still alive at shutdown. */
static void dispose(PCB *p)
{
    while (p) {
        PCB *next = p->next;
        if (p->worker.pid > 0) {
            worker_close(&p->worker);
            kill(p->worker.pid, SIGCONT); /* EOF lets interrupted workers exit. */
            wait_child(p->worker.pid, NULL, 0);
        }
        free(p);
        p = next;
    }
}

/* Parse one nonnegative integer from the scheduler's launch arguments. */
static int number(const char *text)
{
    char *end;
    errno = 0;
    long n = strtol(text, &end, 10);
    return errno || end == text || *end || n < 0 || n > INT_MAX ? -1 : (int)n;
}

/* Read the generator's settings, run the scheduler, and release its state. */
int main(int argc, char **argv)
{
    if (argc != 6) {
        fprintf(stderr, "Usage: scheduler.out QUEUE_ID ALGORITHM QUANTUM SWITCH_TICKS RESOURCES_PATH\n");
        return EXIT_FAILURE;
    }
    Scheduler s = { .queue = number(argv[1]), .algorithm = number(argv[2]),
                    .quantum = number(argv[3]), .delay = number(argv[4]) };
    if (s.queue < 0 || s.algorithm < ALGORITHM_SJF || s.algorithm > ALGORITHM_HPF_AGING ||
        (s.algorithm == ALGORITHM_RR ? s.quantum < 1 || s.delay < 0 : s.quantum != 0 || s.delay != 1)) {
        fprintf(stderr, "Invalid scheduler parameters\n");
        return EXIT_FAILURE;
    }
    if (s.algorithm == ALGORITHM_HPF || s.algorithm == ALGORITHM_HPF_AGING) {
        ResourceUse *uses;
        size_t count;
        if (resource_plan_load(argv[5], &uses, &count)) {
            perror(argv[5]);
            return EXIT_FAILURE;
        }
        s.hpf = hpf_create(uses, count);
        resource_plan_free(uses, count);
        if (!s.hpf) {
            perror("Create HPF policy");
            return EXIT_FAILURE;
        }
    }
    initClk();
    s.report.log = fopen("scheduler.log", "w");
    s.report.perf = fopen("scheduler.perf", "w");
    int failed = shmaddr == (void *)-1 || !s.report.log || !s.report.perf ||
                 signal(SIGPIPE, SIG_IGN) == SIG_ERR || simulate(&s);
    if (failed)
        perror("Scheduler");
    dispose(s.running);
    dispose(s.ready.head);
    dispose(s.blocked.head);
    if (s.hpf)
        hpf_destroy(s.hpf);
    if (s.report.log && fclose(s.report.log))
        failed = 1;
    if (s.report.perf && fclose(s.report.perf))
        failed = 1;
    if (shmaddr != (void *)-1)
        destroyClk(false);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
