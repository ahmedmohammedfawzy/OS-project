#ifndef WORKLOAD_H
#define WORKLOAD_H

#include <stddef.h>

typedef struct {
    int id;
    int arrival;
    int runtime;
    int priority;
} JobSpec;

typedef struct {
    int job_id;
    const char *resource_id;
    int capture_time;
    int release_time;
} ResourceUse;

/* On success the caller owns the arrays. Jobs are returned in ID order.
 * Resource uses are sorted by job ID and capture time. */
int job_list_load(const char *path, JobSpec **jobs, size_t *count);
int resource_plan_load(const char *path, ResourceUse **uses, size_t *count);
void resource_plan_free(ResourceUse *uses, size_t count);

#endif
