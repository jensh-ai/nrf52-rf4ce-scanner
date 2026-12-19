/* Minimal IEEE 802.15.4 data frame parser and builder (2003/2006 format). */

#ifndef MAC_H
#define MAC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MAC_ADDR_NONE	0
#define MAC_ADDR_SHORT	2
#define MAC_ADDR_LONG	3

#define MAC_FRAME_DATA	1
#define MAC_BROADCAST	0xffff

struct mac_addr {
	uint8_t mode;		/* MAC_ADDR_* */
	uint16_t pan;
	uint16_t short_addr;
	uint8_t ieee[8];	/* over-the-air (little endian) order */
};

struct mac_frame {
	uint8_t type;
	bool ack_request;
	uint8_t seq;
	struct mac_addr dst;
	struct mac_addr src;
	const uint8_t *payload;
	size_t payload_len;
};

/* Returns 0 or -EINVAL for frames this parser does not handle. */
int mac_parse(const uint8_t *psdu, size_t len, struct mac_frame *frame);

/*
 * Write a data frame header into buf (at least 23 bytes); PAN ID
 * compression is used when both PANs are equal. Returns the header length.
 */
size_t mac_build_header(uint8_t *buf, uint8_t seq, bool ack_request,
	const struct mac_addr *dst, const struct mac_addr *src);

bool mac_addr_equal(const struct mac_addr *a, const struct mac_addr *b);

#endif /* MAC_H */
