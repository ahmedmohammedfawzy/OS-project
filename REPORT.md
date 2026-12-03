# Phase 1 CPU Scheduler Report

The simulator schedules one CPU under non-preemptive Shortest Job First (SJF), Round Robin (RR), and preemptive Highest Priority First (HPF) with priority inheritance. The bonus mode adds ready queue aging and demotion to HPF. It runs on Linux using the supplied clock and emits `scheduler.log` and `scheduler.perf` for each run.

## Data structures and IPC

| Structure | Purpose |
|---|---|
| Job array | The generator sorts jobs by arrival tick and ID before sending them. |
| Process control block (PCB) | Stores the job fields, remaining runtime, worker PID and pipe descriptors, and the tick when the job became ready. |
| Linked ready and blocked queues | Hold jobs waiting for the CPU or a resource. Round Robin uses the ready queue in FIFO order. |
| HPF resource table and waiter lists | Track each resource's owner and waiters. Waiters are ordered by priority and then ID. A sorted index finds live jobs by ID. |

The clock publishes each tick in shared memory. The generator sends each tick's arrivals through a System V message queue and marks the batch complete. The scheduler uses two pipes per worker to send CPU tick commands and receive remaining time and completion status. Workers consume no CPU ticks during a context switch.

## Algorithms

| Algorithm | Selection and preemption |
|---|---|
| SJF | Select the ready job with the smallest total runtime. Break ties by arrival, then job ID. A running job continues until completion. |
| RR | Remove jobs from the head of a FIFO queue. At quantum expiry, append an unfinished job behind that tick's arrivals if another job is ready. A lone running job renews its quantum. |
| HPF | Select the smallest effective priority value, breaking ready-queue ties by ID. Preempt a running job only for a strictly higher priority. A resource owner temporarily inherits the priority of a higher-priority waiter and loses that boost at release. |
| HPF with aging and demotion | Improve ready priority by one after 20 consecutive ready ticks and again every five ticks, down to priority zero. Use the better of the aged and inherited priorities. Dispatch resets aging while resource inheritance continues to apply. |

In HPF, capture and release use a job's CPU time. An unavailable resource blocks the requester. Release transfers the resource directly to the highest-priority waiter and makes it ready. When release and capture coincide, the release is processed first.

Algorithm 4 counts consecutive ready time, including context switches. Blocked time does not count. Aging can trigger preemption without a new arrival.

## Results

The following results are for the supplied examples. Each fixture is under `tests/examples`. The SJF and RR examples use different workloads. The last four rows compare Algorithms 3 and 4 on the same two HPF workloads.

| Example | CPU utilization | Average WTA | Average wait | Population standard deviation of WTA |
|---|---:|---:|---:|---:|
| SJF | 78% | 3.06 | 6 | 1.20 |
| RR, quantum 3 and switch delay 1 | 68% | 5.59 | 10 | 3.30 |
| Resource workload, HPF (3) | 65% | 3.31 | 10 | 0.32 |
| Resource workload, HPF with aging (4) | 65% | 3.31 | 10 | 0.32 |
| Aging workload, HPF (3) | 90% | 3.11 | 13 | 2.63 |
| Aging workload, HPF with aging (4) | 88% | 3.20 | 15 | 2.69 |

No job reached 20 consecutive ready ticks on the resource workload, so both HPF modes produced the same log. On the aging workload, P2's first dispatch moved from tick 37 to tick 23. Its initial wait fell from 35 to 21 ticks, but it was then preempted and waited another 15 ticks. Its total wait rose from 35 to 36 ticks, and P1 waited three ticks longer. The extra context switch lowered utilization from 90% to 88%. Aging gave P2 earlier CPU access on this workload while increasing average wait and average WTA.

`make test` compares every run's complete scheduler log and performance report with its expected files.

## TA-approved assumptions

No additional TA-approved assumptions.

## Workload distribution and time estimates

| Student | Task | Estimated hours |
|---|---|---:|
| Ahmed | Workload parsing  | 2 |
| Ahmed | Process Generator | 4 |
| Ahmed | Worker and Generator IPC | 3 |
| Amin | Scheduler loop | 4 |
| Amin | SJF, Round Robin | 3 |
| Amin | Event log and performance calculations | 2 |
| Mohamed | HPF resource handling and priority inheritance | 5 |
| Mohamed | HPF aging and demotion | 3 |
| Mohamed | HPF tests and results comparison | 2 |
| Ahmed | Final integration and report  | 2 |
