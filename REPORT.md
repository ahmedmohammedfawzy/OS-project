# Phase 1 CPU Scheduler Report

The simulator schedules one CPU under non-preemptive Shortest Job First (SJF), Round Robin (RR), and preemptive Highest Priority First (HPF) with priority inheritance. The bonus mode adds ready queue aging and demotion to HPF. It runs on Linux using the supplied clock and emits `scheduler.log` and `scheduler.perf` for each run.

## Data structures and IPC

| Structure | Purpose |
|---|---|
| Process array | The generator reads `processes.txt` and sorts processes by arrival time and ID before sending them. |
| Process control block (PCB) | Stores the process fields, remaining runtime, child PID, held/waiting resource index, and the tick when it entered the ready queue. |
| Linked ready and blocked queues | Hold processes waiting for the CPU or a resource. Round Robin uses the ready queue in FIFO order. |
| Resource and request arrays | Track each resource's current owner and the capture/release schedule from `resources.txt`. |

The clock publishes each tick in shared memory (`SHKEY`). The generator sends each tick's arrivals through a System V message queue (`MSG_ARRIVAL`), followed by `MSG_TICK_DONE` and finally `MSG_ALL_DONE`. The scheduler synchronizes with each running `process.out` using `SIGUSR1` (tick) and `SIGUSR2` (acknowledgment), and pauses/resumes processes using `SIGSTOP` and `SIGCONT`.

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
