#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "work.h"

/*
 * Stratum v1 messages from the pool, decoded. No sockets, tasks or locks:
 * stratum.c acts on the result, and the host tests feed it lines.
 */

/* Ids of the requests this miner sends; a share's id is SUBMIT_ID_BASE or more. */
#define STRATUM_ID_SUBSCRIBE 1
#define STRATUM_ID_SUGGEST 2
#define STRATUM_ID_AUTHORIZE 3
#define STRATUM_ID_SUBMIT_BASE 10

#define EXTRANONCE1_MAX 64

typedef enum {
    STRATUM_IGNORED,    /* nothing this miner acts on, or a message too broken to act on */
    STRATUM_BAD_JSON,
    STRATUM_NOTIFY,     /* ok: a job is in *job; not ok: the job could not be used */
    STRATUM_DIFFICULTY, /* difficulty, always more than 0 */
    STRATUM_SUBSCRIBED, /* ok: extranonce1 and en2_size are set */
    STRATUM_AUTHORIZED, /* ok: the pool took the worker name */
    STRATUM_SUBMITTED,  /* ok: the pool took the share */
} stratum_kind_t;

typedef struct {
    stratum_kind_t kind;
    bool ok;
    double difficulty;
    char extranonce1[EXTRANONCE1_MAX];
    size_t en2_size;
    char job_id[JOB_ID_MAX]; /* of a notify, also one that could not be used */
} stratum_msg_t;

/*
 * Decodes one line from the pool. A mining.notify is built into *job with the
 * extranonce1 and en2_size of the subscription, and is ignored while there is
 * none; job->difficulty is left at 0 for the caller to set.
 */
stratum_kind_t stratum_parse(const char *text, const char *extranonce1, size_t en2_size, stratum_msg_t *msg,
                             job_t *job);
