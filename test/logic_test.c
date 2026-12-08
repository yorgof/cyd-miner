/*
 * Host-side checks of the parts of the firmware that only decide things:
 * pool messages, setup DNS answers and settings from the web page.
 *
 *   gcc -Imain -I/usr/include/cjson -o logic_test test/logic_test.c main/stratum_msg.c \
 *       main/dns_answer.c main/settings_form.c main/work.c main/sha256.c -lcjson
 */
#include <stdio.h>
#include <string.h>
#include "app.h"
#include "cJSON.h"
#include "dns_answer.h"
#include "sha256.h"
#include "stratum_msg.h"

static int failures;

#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
            failures++;                                                \
        }                                                              \
    } while (0)

/* ---- pool messages ---- */

/* Block 100000 as a mining.notify; see job_test in host_test.c. */
#define NOTIFY_100000(prevhash, branches)                                                                           \
    "{\"id\":null,\"method\":\"mining.notify\",\"params\":[\"100000\",\"" prevhash "\","                          \
    "\"01000000010000000000000000000000000000000000000000000000000000000000000000ffffffff08\","                     \
    "\"ffffffff0100f2052a010000004341041b0e8c2567c12536aa13357b79a073dc4444acb83c4ec7a0e2f99dd7457516c58"          \
    "17242da796924ca4e99947d087fedf9ce467cb9f7c6287078f801df276fdf84ac00000000\","                                 \
    "[" branches "],\"00000001\",\"1b04864c\",\"4d1b2237\",true]}"
#define PREV_100000 "1901125004612a1701c3a621d930d31d36b607df1fccc2160002d01c00000000"
#define BRANCHES_100000                                                                                             \
    "\"c40297f730dd7b5a99567eb8d27b78758f607507c52292d02d4031895b52f2ff\","                                       \
    "\"49aef42d78e3e9999c9e6ec9e1dddd6cb880bf3b076a03be1318ca789089308e\""

static void stratum_tests(void)
{
    static job_t job;
    stratum_msg_t m;

    CHECK(stratum_parse("{not json", "", 0, &m, &job) == STRATUM_BAD_JSON);
    CHECK(stratum_parse("[1,2]", "", 0, &m, &job) == STRATUM_IGNORED);

    /* subscribe */
    CHECK(stratum_parse("{\"id\":1,\"result\":[[[\"mining.notify\",\"ae6812eb4cd7735a\"]],\"08000002\",4],\"error\":null}",
                        "", 0, &m, &job) == STRATUM_SUBSCRIBED);
    CHECK(m.ok && !strcmp(m.extranonce1, "08000002") && m.en2_size == 4);
    CHECK(stratum_parse("{\"id\":1,\"result\":[[],\"08000002\",0]}", "", 0, &m, &job) == STRATUM_SUBSCRIBED && !m.ok);
    CHECK(stratum_parse("{\"id\":1,\"result\":[[],\"08000002\",9]}", "", 0, &m, &job) == STRATUM_SUBSCRIBED && !m.ok);
    CHECK(stratum_parse("{\"id\":1,\"result\":[[],\"08000002\"]}", "", 0, &m, &job) == STRATUM_SUBSCRIBED && !m.ok);
    CHECK(stratum_parse("{\"id\":1,\"result\":null,\"error\":[20,\"no\",null]}", "", 0, &m, &job) == STRATUM_SUBSCRIBED &&
          !m.ok);
    CHECK(stratum_parse("{\"id\":1,\"result\":[[],\"0123456789012345678901234567890123456789012345678901234567890123\",4]}",
                        "", 0, &m, &job) == STRATUM_SUBSCRIBED &&
          !m.ok); /* 64 characters leave no room for the terminator */

    /* difficulty */
    CHECK(stratum_parse("{\"id\":null,\"method\":\"mining.set_difficulty\",\"params\":[0.001]}", "", 0, &m, &job) ==
              STRATUM_DIFFICULTY &&
          m.difficulty == 0.001);
    CHECK(stratum_parse("{\"method\":\"mining.set_difficulty\",\"params\":[0]}", "", 0, &m, &job) == STRATUM_IGNORED);
    CHECK(stratum_parse("{\"method\":\"mining.set_difficulty\",\"params\":[-1]}", "", 0, &m, &job) == STRATUM_IGNORED);
    CHECK(stratum_parse("{\"method\":\"mining.set_difficulty\",\"params\":[\"1\"]}", "", 0, &m, &job) == STRATUM_IGNORED);
    CHECK(stratum_parse("{\"method\":\"mining.set_difficulty\"}", "", 0, &m, &job) == STRATUM_IGNORED);

    /* notify: built with the subscription's extranonce1, it gives block 100000 */
    const char *notify = NOTIFY_100000(PREV_100000, BRANCHES_100000);
    CHECK(stratum_parse(notify, "", 4, &m, &job) == STRATUM_IGNORED); /* not subscribed yet */
    CHECK(stratum_parse(notify, "044c8604", 4, &m, &job) == STRATUM_NOTIFY && m.ok && !strcmp(m.job_id, "100000"));
    CHECK(job.difficulty == 0 && job.n_branch == 2);
    work_t work;
    uint32_t digest[8];
    job.difficulty = 1;
    work_build(&job, 0x0206021bu, &work);
    sha256_mine(work.midstate, work.tail, 0x0f2b5710u, digest);
    char hex[65];
    for (int i = 0; i < 32; i++) sprintf(hex + i * 2, "%02x", (uint8_t)(digest[7 - i / 4] >> (8 * (i % 4))));
    CHECK(!strcmp(hex, "000000000003ba27aa200b1cecaad478d2b00432346c3f1f3986da1afd33e506"));

    CHECK(stratum_parse(NOTIFY_100000("00", BRANCHES_100000), "044c8604", 4, &m, &job) == STRATUM_NOTIFY && !m.ok &&
          !strcmp(m.job_id, "100000"));
    CHECK(stratum_parse(NOTIFY_100000(PREV_100000, "1"), "044c8604", 4, &m, &job) == STRATUM_IGNORED);
    CHECK(stratum_parse("{\"method\":\"mining.notify\",\"params\":[\"1\",\"" PREV_100000 "\"]}", "044c8604", 4, &m,
                        &job) == STRATUM_IGNORED);
    char many[4096] = "", *p = many;
    for (int i = 0; i <= MERKLE_MAX; i++) p += sprintf(p, "%s\"%064d\"", i ? "," : "", 0);
    char line[8192];
    snprintf(line, sizeof(line),
             "{\"method\":\"mining.notify\",\"params\":[\"1\",\"%s\",\"00\",\"00\",[%s],\"00000001\",\"1b04864c\","
             "\"4d1b2237\",true]}",
             PREV_100000, many);
    CHECK(stratum_parse(line, "044c8604", 4, &m, &job) == STRATUM_IGNORED); /* one branch too many */

    /* replies to the miner's requests */
    CHECK(stratum_parse("{\"id\":3,\"result\":true,\"error\":null}", "", 0, &m, &job) == STRATUM_AUTHORIZED && m.ok);
    CHECK(stratum_parse("{\"id\":3,\"result\":false,\"error\":[24,\"x\",null]}", "", 0, &m, &job) == STRATUM_AUTHORIZED &&
          !m.ok);
    CHECK(stratum_parse("{\"id\":10,\"result\":true,\"error\":null}", "", 0, &m, &job) == STRATUM_SUBMITTED && m.ok);
    CHECK(stratum_parse("{\"id\":4711,\"result\":null,\"error\":[23,\"Low difficulty share\",null]}", "", 0, &m, &job) ==
              STRATUM_SUBMITTED &&
          !m.ok);
    CHECK(stratum_parse("{\"id\":2,\"result\":true}", "", 0, &m, &job) == STRATUM_IGNORED);
    CHECK(stratum_parse("{\"id\":null,\"result\":true}", "", 0, &m, &job) == STRATUM_IGNORED);
    CHECK(stratum_parse("{\"id\":5,\"method\":\"client.reconnect\",\"params\":[]}", "", 0, &m, &job) == STRATUM_IGNORED);
}

/* ---- setup DNS ---- */

/* A query for example.com with the given type; returns its length. */
static int query(uint8_t *buf, unsigned type)
{
    static const uint8_t head[] = {0x12, 0x34, 0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0,
                                   7, 'e', 'x', 'a', 'm', 'p', 'l', 'e', 3, 'c', 'o', 'm', 0};
    memcpy(buf, head, sizeof(head));
    uint8_t tail[] = {0, (uint8_t)type, 0, 1};
    memcpy(buf + sizeof(head), tail, 4);
    return sizeof(head) + 4;
}

static void dns_tests(void)
{
    uint8_t buf[512];
    const uint8_t ip[4] = {192, 168, 4, 1};
    uint32_t addr;
    memcpy(&addr, ip, 4);

    int len = query(buf, 1);
    int n = dns_answer(buf, len, sizeof(buf), addr);
    CHECK(n == len + 16);
    CHECK(buf[0] == 0x12 && buf[1] == 0x34);                  /* same id */
    CHECK(buf[2] == 0x85 && buf[3] == 0x80);                  /* response, authoritative, recursion as asked */
    CHECK(buf[5] == 1 && buf[7] == 1 && buf[9] == 0 && buf[11] == 0);
    CHECK(buf[len] == 0xC0 && buf[len + 1] == 12);            /* the name, by pointer to the question */
    CHECK(buf[len + 3] == 1 && buf[len + 11] == 4);           /* type A, 4 bytes of data */
    CHECK(!memcmp(buf + len + 12, ip, 4));

    len = query(buf, 28); /* AAAA: no address, no error */
    CHECK(dns_answer(buf, len, sizeof(buf), addr) == len && buf[7] == 0 && buf[3] == 0x80);

    len = query(buf, 1);
    buf[len] = 0x29; /* an EDNS record after the question is dropped */
    CHECK(dns_answer(buf, len + 11, sizeof(buf), addr) == len + 16 && buf[11] == 0);

    len = query(buf, 1);
    CHECK(dns_answer(buf, len, len + 15, addr) == 0); /* no room for the answer */
    CHECK(dns_answer(buf, len - 1, sizeof(buf), addr) == 0); /* class cut off */
    CHECK(dns_answer(buf, 11, sizeof(buf), addr) == 0);      /* shorter than a header */
    query(buf, 1);
    buf[2] |= 0x80; /* a response, not a query */
    CHECK(dns_answer(buf, len, sizeof(buf), addr) == 0);
    query(buf, 1);
    buf[5] = 2; /* two questions */
    CHECK(dns_answer(buf, len, sizeof(buf), addr) == 0);
    /* A compressed name, in a packet long enough that 0xC0 read as a label length would still fit. */
    query(buf, 1);
    memset(buf + 12, 0, 200);
    buf[12] = 0xC0;
    buf[13] = 12;
    buf[207] = 1; /* type A, class IN after where 192 bytes of label would end */
    buf[209] = 1;
    CHECK(dns_answer(buf, 210, sizeof(buf), addr) == 0);
    query(buf, 1);
    buf[12] = 63; /* a label running past the end */
    CHECK(dns_answer(buf, len, sizeof(buf), addr) == 0);
}

/* ---- settings from the web page ---- */

static const char *apply(const char *json, settings_t *s)
{
    cJSON *j = cJSON_Parse(json);
    const char *wrong = settings_apply(j, s);
    cJSON_Delete(j);
    return wrong;
}

static void settings_tests(void)
{
    const settings_t base = {
        .wifi_ssid = "home", .wifi_pass = "password1", .pool_host = "public-pool.io", .pool_port = 21496,
        .btc_address = "bc1qexample", .worker = "cyd", .currency = "USD", .admin_pass = "longoldpassword",
    };
    settings_t s = base;

    CHECK(apply("{}", &s) == NULL && !memcmp(&s, &base, sizeof(s))); /* nothing given, nothing changed */
    CHECK(apply("{\"ssid\":\"Cafe \\\"5G\\\"\",\"wifi_pass\":\"\",\"pool_host\":\"solo.ckpool.org\",\"pool_port\":3333,"
                "\"address\":\"1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2\",\"worker\":\"desk_1\",\"currency\":\"EUR\","
                "\"flip\":true,\"admin_pass\":\"new\"}",
                &s) == NULL);
    CHECK(!strcmp(s.wifi_ssid, "Cafe \"5G\"") && !s.wifi_pass[0] && !strcmp(s.pool_host, "solo.ckpool.org"));
    CHECK(s.pool_port == 3333 && !strcmp(s.worker, "desk_1") && !strcmp(s.currency, "EUR") && s.lcd_flip);
    CHECK(!strcmp(s.admin_pass, "new"));
    static const char zeros[sizeof(s.admin_pass)];
    CHECK(!memcmp(s.admin_pass + 3, zeros, sizeof(s.admin_pass) - 3)); /* nothing left of the old password */

    struct {
        const char *json;
    } bad[] = {
        {"{\"ssid\":\"\"}"},
        {"{\"ssid\":\"012345678901234567890123456789012\"}"}, /* 33 */
        {"{\"ssid\":5}"},
        {"{\"wifi_pass\":\"short\"}"},
        {"{\"wifi_pass\":\"01234567890123456789012345678901234567890123456789012345678901234\"}"}, /* 65 */
        {"{\"pool_host\":\"\"}"},
        {"{\"pool_host\":\"pool.example\\\",\\\"x\"}"},
        {"{\"pool_host\":\"pool example\"}"},
        {"{\"pool_port\":0}"},
        {"{\"pool_port\":65536}"},
        {"{\"pool_port\":\"3333\"}"},
        {"{\"address\":\"\"}"},
        {"{\"address\":\"bc1q\\\"\"}"},
        {"{\"worker\":\"a.b\"}"},
        {"{\"worker\":\"01234567890123456789012345678901\"}"}, /* 32 */
        {"{\"currency\":\"XXX\"}"},
        {"{\"currency\":\"usd\"}"},
        {"{\"currency\":\"US\"}"},
        {"{\"admin_pass\":\"012345678901234567890123456789012\"}"}, /* 33 */
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        s = base;
        const char *wrong = apply(bad[i].json, &s);
        if (!wrong) printf("FAIL accepted %s\n", bad[i].json);
        failures += !wrong;
    }

    /* the first setup: nothing saved yet, and no network or address given */
    settings_t fresh = {.pool_host = "public-pool.io", .pool_port = 21496, .currency = "USD"};
    s = fresh;
    CHECK(apply("{\"ssid\":\"home\"}", &s) != NULL);
    s = fresh;
    CHECK(apply("{\"address\":\"bc1q\"}", &s) != NULL);
    s = fresh;
    CHECK(apply("{\"ssid\":\"home\",\"address\":\"bc1q\"}", &s) == NULL);
}

int main(void)
{
    stratum_tests();
    dns_tests();
    settings_tests();
    printf("logic        %s\n", failures ? "FAIL" : "ok");
    return failures != 0;
}
