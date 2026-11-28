#ifndef SCHEDULER_CONFIG_H
#define SCHEDULER_CONFIG_H

/* Scheduler invocation (all numeric arguments are decimal):
 * scheduler.out QUEUE_ID ALGORITHM QUANTUM SWITCH_TICKS RESOURCES_PATH
 * QUANTUM is zero outside RR; RESOURCES_PATH is empty outside HPF.
 * The generator owns the clock and queue. The scheduler detaches from
 * the clock with destroyClk(false) and exits after all jobs finish. */
typedef enum {
    ALGORITHM_SJF = 1,
    ALGORITHM_RR,
    ALGORITHM_HPF,
    ALGORITHM_HPF_AGING
} SchedulingAlgorithm;

#endif
