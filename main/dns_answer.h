#pragma once
#include <stdint.h>

/*
 * Turns the DNS query in buf (len bytes, room for cap) into its answer: every
 * name has the given IPv4 address, in network byte order. Returns the
 * answer's length, 0 when the query gets none.
 */
int dns_answer(uint8_t *buf, int len, int cap, uint32_t address);
