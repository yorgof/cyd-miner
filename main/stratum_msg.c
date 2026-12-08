#include "stratum_msg.h"
#include <string.h>
#include "cJSON.h"

static const char *str_at(const cJSON *arr, int i)
{
    const cJSON *item = cJSON_GetArrayItem(arr, i);
    return cJSON_IsString(item) ? item->valuestring : NULL;
}

static stratum_kind_t notify(const cJSON *params, const char *extranonce1, size_t en2_size, stratum_msg_t *msg,
                             job_t *job)
{
    const char *branches[MERKLE_MAX];
    const cJSON *list = cJSON_GetArrayItem(params, 4);
    int n = cJSON_GetArraySize(list);
    const char *f[7];
    static const int idx[] = {0, 1, 2, 3, 5, 6, 7}; /* id, prevhash, coinb1, coinb2, version, nbits, ntime */

    for (int i = 0; i < 7; i++) {
        if (!(f[i] = str_at(params, idx[i]))) return STRATUM_IGNORED;
    }
    if (n > MERKLE_MAX || !extranonce1[0]) return STRATUM_IGNORED;
    for (int i = 0; i < n; i++) {
        if (!(branches[i] = str_at(list, i))) return STRATUM_IGNORED;
    }
    strncpy(msg->job_id, f[0], sizeof(msg->job_id) - 1);
    msg->ok = job_build(job, f[0], f[1], f[2], extranonce1, en2_size, f[3], branches, n, f[4], f[5], f[6]);
    return STRATUM_NOTIFY;
}

static stratum_kind_t decode(const cJSON *root, const char *extranonce1, size_t en2_size, stratum_msg_t *msg,
                             job_t *job)
{
    const cJSON *method = cJSON_GetObjectItem(root, "method");
    const cJSON *params = cJSON_GetObjectItem(root, "params");
    const cJSON *id = cJSON_GetObjectItem(root, "id");
    const cJSON *result = cJSON_GetObjectItem(root, "result");

    if (cJSON_IsString(method)) {
        if (!strcmp(method->valuestring, "mining.notify")) return notify(params, extranonce1, en2_size, msg, job);
        if (!strcmp(method->valuestring, "mining.set_difficulty")) {
            const cJSON *d = cJSON_GetArrayItem(params, 0);
            if (!cJSON_IsNumber(d) || !(d->valuedouble > 0)) return STRATUM_IGNORED;
            msg->difficulty = d->valuedouble;
            return STRATUM_DIFFICULTY;
        }
        return STRATUM_IGNORED;
    }
    if (!cJSON_IsNumber(id)) return STRATUM_IGNORED;

    double n = id->valuedouble;
    if (n == STRATUM_ID_SUBSCRIBE) {
        const char *en1 = str_at(result, 1);
        const cJSON *size = cJSON_GetArrayItem(result, 2);
        /* an extranonce2 of 1 to 8 bytes is what work_build can count with */
        msg->ok = en1 && strlen(en1) < sizeof(msg->extranonce1) && cJSON_IsNumber(size) && size->valuedouble >= 1 &&
                  size->valuedouble <= 8;
        if (msg->ok) {
            strcpy(msg->extranonce1, en1);
            msg->en2_size = (size_t)size->valuedouble;
        }
        return STRATUM_SUBSCRIBED;
    }
    msg->ok = cJSON_IsTrue(result);
    if (n == STRATUM_ID_AUTHORIZE) return STRATUM_AUTHORIZED;
    if (n >= STRATUM_ID_SUBMIT_BASE) return STRATUM_SUBMITTED;
    return STRATUM_IGNORED;
}

stratum_kind_t stratum_parse(const char *text, const char *extranonce1, size_t en2_size, stratum_msg_t *msg,
                             job_t *job)
{
    memset(msg, 0, sizeof(*msg));
    cJSON *root = cJSON_Parse(text);
    if (!root) return msg->kind = STRATUM_BAD_JSON;
    msg->kind = decode(root, extranonce1, en2_size, msg, job);
    cJSON_Delete(root);
    return msg->kind;
}
