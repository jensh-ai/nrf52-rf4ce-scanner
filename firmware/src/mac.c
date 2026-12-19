/* Minimal IEEE 802.15.4 data frame parser and builder. */

#include <errno.h>
#include <string.h>
#include <zephyr/sys/byteorder.h>

#include "mac.h"

static int read_addr(const uint8_t *p, size_t left, uint8_t mode, struct mac_addr *a)
{
	a->mode = mode;
	if (mode == MAC_ADDR_SHORT) {
		if (left < 2)
			return -EINVAL;
		a->short_addr = sys_get_le16(p);
		return 2;
	}
	if (mode == MAC_ADDR_LONG) {
		if (left < 8)
			return -EINVAL;
		memcpy(a->ieee, p, 8);
		return 8;
	}
	return mode == MAC_ADDR_NONE ? 0 : -EINVAL;
}

int mac_parse(const uint8_t *psdu, size_t len, struct mac_frame *f)
{
	uint16_t fcf;
	size_t off = 3;
	int n;

	if (len < 3)
		return -EINVAL;
	memset(f, 0, sizeof(*f));
	fcf = sys_get_le16(psdu);
	f->type = fcf & 0x07;
	f->ack_request = fcf & 0x20;
	f->seq = psdu[2];
	/* No 802.15.4-2015 frames, no MAC security. */
	if (((fcf >> 12) & 0x03) > 1 || (fcf & 0x08))
		return -EINVAL;

	f->dst.mode = (fcf >> 10) & 0x03;
	f->src.mode = (fcf >> 14) & 0x03;

	if (f->dst.mode != MAC_ADDR_NONE) {
		if (len < off + 2)
			return -EINVAL;
		f->dst.pan = sys_get_le16(psdu + off);
		off += 2;
		n = read_addr(psdu + off, len - off, f->dst.mode, &f->dst);
		if (n < 0)
			return n;
		off += n;
	}
	if (f->src.mode != MAC_ADDR_NONE) {
		if ((fcf & 0x40) && f->dst.mode != MAC_ADDR_NONE) {
			f->src.pan = f->dst.pan;
		} else {
			if (len < off + 2)
				return -EINVAL;
			f->src.pan = sys_get_le16(psdu + off);
			off += 2;
		}
		n = read_addr(psdu + off, len - off, f->src.mode, &f->src);
		if (n < 0)
			return n;
		off += n;
	}
	f->payload = psdu + off;
	f->payload_len = len - off;
	return 0;
}

static size_t put_addr(uint8_t *p, const struct mac_addr *a)
{
	if (a->mode == MAC_ADDR_SHORT) {
		sys_put_le16(a->short_addr, p);
		return 2;
	}
	memcpy(p, a->ieee, 8);
	return 8;
}

size_t mac_build_header(uint8_t *buf, uint8_t seq, bool ack_request,
	const struct mac_addr *dst, const struct mac_addr *src)
{
	bool compress = dst->pan == src->pan;
	uint16_t fcf = MAC_FRAME_DATA | (ack_request ? 0x20 : 0) | (compress ? 0x40 : 0) |
		((uint16_t)dst->mode << 10) | ((uint16_t)src->mode << 14);
	size_t off = 3;

	sys_put_le16(fcf, buf);
	buf[2] = seq;
	sys_put_le16(dst->pan, buf + off);
	off += 2;
	off += put_addr(buf + off, dst);
	if (!compress) {
		sys_put_le16(src->pan, buf + off);
		off += 2;
	}
	off += put_addr(buf + off, src);
	return off;
}

bool mac_addr_equal(const struct mac_addr *a, const struct mac_addr *b)
{
	if (a->mode != b->mode)
		return false;
	if (a->mode == MAC_ADDR_SHORT)
		return a->pan == b->pan && a->short_addr == b->short_addr;
	if (a->mode == MAC_ADDR_LONG)
		return !memcmp(a->ieee, b->ieee, 8);
	return true;
}
