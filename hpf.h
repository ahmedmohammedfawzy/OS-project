#ifndef HPF_H
#define HPF_H

#include "workload.h"

typedef struct HpfState HpfState;

typedef struct {
    int running_blocked;
    int waiter_readied;
    int ready_job_id; /* Present only when waiter_readied is set. */
} HpfEvents;

/* Copies the resource plan. Register each job on arrival before scheduling
 * it. Return NULL/-1 with errno if allocation or input validation fails. */
HpfState *hpf_create(const ResourceUse *uses, size_t count);
void hpf_destroy(HpfState *hpf);
int hpf_add_job(HpfState *hpf, const JobSpec *job);

/* Call once with each newly acknowledged executed time of a running job,
 * including its final tick, which releases resources and unregisters the job.
 * Apply returned PCB transitions before deciding whether to preempt. */
HpfEvents hpf_on_cpu_tick(HpfState *hpf, int job_id, int executed);
/* Returns -1 for an unregistered job. Smaller values mean higher priority. */
int hpf_effective_priority(const HpfState *hpf, int job_id);

#endif
