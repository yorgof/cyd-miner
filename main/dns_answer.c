#include "dns_answer.h"
#include <stdbool.h>
#include <string.h>

#define HEADER_LEN 12
#define TYPE_A 1
#define CLASS_IN 1
#define TTL_SECONDS 60

static unsigned get16(const uint8_t *p)
{
    return (unsigned)p[0] << 8 | p[1];
}

int dns_answer(uint8_t *buf, int len, int cap, uint32_t address)
{
    /* a standard query with one question, which is all a resolver sends */
    if (len < HEADER_LEN || (buf[2] & 0xF8) || get16(buf + 4) != 1) return 0;

    int end = HEADER_LEN;
    while (end < len && buf[end]) {
        if (buf[end] & 0xC0) return 0; /* a question has no reason to be compressed */
        end += buf[end] + 1;
    }
    end += 5; /* the root label, type and class */
    if (end > len) return 0;

    bool known = get16(buf + end - 4) == TYPE_A && get16(buf + end - 2) == CLASS_IN;
    buf[2] = 0x84 | (buf[2] & 1); /* response, authoritative, recursion desired as asked */
    buf[3] = 0x80;                /* recursion available, no error */
    memset(buf + 6, 0, 6);
    buf[7] = known; /* one answer, or none: there is no IPv6 here to give an address for */
    if (!known) return end;

    static const uint8_t record[] = {0xC0, HEADER_LEN, 0, TYPE_A, 0, CLASS_IN, 0, 0, 0, TTL_SECONDS, 0, 4};
    if (end + (int)sizeof(record) + 4 > cap) return 0;
    memcpy(buf + end, record, sizeof(record));
    memcpy(buf + end + sizeof(record), &address, 4);
    return end + sizeof(record) + 4;
}
