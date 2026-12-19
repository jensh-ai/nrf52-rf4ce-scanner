/*
 * Translate remote key frames into USB HID reports.
 *
 * ZID (profile 0x02): the remote's keyboard report `05 01 02 <modifiers>
 * <6 usages>` is forwarded as it is.
 * ZRC 1.0 (profile 0x01): `<action> <HDMI-CEC code>` with action 1 pressed,
 * 2 repeated, 3 released. CEC codes map to a keyboard usage or a consumer
 * control usage; unknown codes are ignored. Repeats only keep the key held,
 * the host does the auto-repeat.
 */
#include <string.h>
#include <zephyr/kernel.h>

#include "keys.h"

#define PROFILE_ZRC10	0x01
#define PROFILE_ZID	0x02

#define ZRC_PRESSED	0x01
#define ZRC_REPEATED	0x02
#define ZRC_RELEASED	0x03

#define ZID_REPORT_LEN	10
#define NUM_USAGES	6

struct cec_map {
	uint8_t cec;
	uint8_t key;		/* keyboard usage, 0 = consumer */
	uint16_t consumer;	/* consumer control usage */
};

static const struct cec_map cec_map[] = {
	{ 0x00, 0x28, 0 },	/* Select -> Enter */
	{ 0x01, 0x52, 0 },	/* Up */
	{ 0x02, 0x51, 0 },	/* Down */
	{ 0x03, 0x50, 0 },	/* Left */
	{ 0x04, 0x4f, 0 },	/* Right */
	{ 0x09, 0, 0x0223 },	/* Root menu -> AC Home */
	{ 0x0d, 0x29, 0 },	/* Exit -> Escape */
	{ 0x20, 0x27, 0 },	/* 0 */
	{ 0x21, 0x1e, 0 },	/* 1 */
	{ 0x22, 0x1f, 0 },
	{ 0x23, 0x20, 0 },
	{ 0x24, 0x21, 0 },
	{ 0x25, 0x22, 0 },
	{ 0x26, 0x23, 0 },
	{ 0x27, 0x24, 0 },
	{ 0x28, 0x25, 0 },
	{ 0x29, 0x26, 0 },	/* 9 */
	{ 0x2b, 0x28, 0 },	/* Enter (the remote's OK) */
	{ 0x30, 0x4b, 0 },	/* Channel up -> Page Up */
	{ 0x31, 0x4e, 0 },	/* Channel down -> Page Down */
	{ 0x40, 0, 0x0030 },	/* Power */
	{ 0x41, 0, 0x00e9 },	/* Volume up */
	{ 0x42, 0, 0x00ea },	/* Volume down */
	{ 0x43, 0, 0x00e2 },	/* Mute */
	{ 0x44, 0, 0x00b0 },	/* Play */
	{ 0x45, 0, 0x00b7 },	/* Stop */
	{ 0x46, 0, 0x00b1 },	/* Pause */
	{ 0x47, 0, 0x00b2 },	/* Record */
	{ 0x48, 0, 0x00b4 },	/* Rewind */
	{ 0x49, 0, 0x00b3 },	/* Fast forward */
	{ 0x4b, 0, 0x00b5 },	/* Forward -> Next track */
	{ 0x4c, 0, 0x00b6 },	/* Backward -> Previous track */
	{ 0x61, 0, 0x00cd },	/* Pause-play */
	{ 0x71, 0x3a, 0 },	/* F1 (blue) */
	{ 0x72, 0x3b, 0 },	/* F2 (red) */
	{ 0x73, 0x3c, 0 },	/* F3 (green) */
	{ 0x74, 0x3d, 0 },	/* F4 (yellow) */
};

static struct {
	uint8_t zid_mod;
	uint8_t zid_keys[NUM_USAGES];
	const struct cec_map *zrc;	/* held ZRC key */
	int64_t zrc_seen;
} k;

static const struct cec_map *find_cec(uint8_t cec)
{
	for (size_t i = 0; i < ARRAY_SIZE(cec_map); i++) {
		if (cec_map[i].cec == cec)
			return &cec_map[i];
	}
	return NULL;
}

static void send_keyboard(void)
{
	uint8_t r[KEYS_KEYBOARD_LEN] = { KEYS_REPORT_KEYBOARD, k.zid_mod, 0 };
	size_t n = 0;

	for (size_t i = 0; i < NUM_USAGES; i++) {
		if (k.zid_keys[i])
			r[3 + n++] = k.zid_keys[i];
	}
	if (k.zrc && k.zrc->key && n < NUM_USAGES)
		r[3 + n] = k.zrc->key;
	hid_send(r, sizeof(r));
}

static void send_consumer(uint16_t usage)
{
	uint8_t r[KEYS_CONSUMER_LEN] = { KEYS_REPORT_CONSUMER, usage & 0xff, usage >> 8 };

	hid_send(r, sizeof(r));
}

static void zrc_release(void)
{
	const struct cec_map *m = k.zrc;

	if (!m)
		return;
	k.zrc = NULL;
	if (m->key)
		send_keyboard();
	else
		send_consumer(0);
}

static void zrc_press(const struct cec_map *m)
{
	if (k.zrc == m)
		return;
	zrc_release();
	k.zrc = m;
	if (m->key)
		send_keyboard();
	else
		send_consumer(m->consumer);
}

static void handle_zrc(const uint8_t *body, size_t len)
{
	const struct cec_map *m;

	if (len < 2)
		return;
	m = find_cec(body[1]);
	if (!m)
		return;
	switch (body[0]) {
	case ZRC_PRESSED:
	case ZRC_REPEATED:
		k.zrc_seen = k_uptime_get();
		zrc_press(m);
		break;
	case ZRC_RELEASED:
		if (k.zrc == m)
			zrc_release();
		break;
	}
}

static void handle_zid(const uint8_t *body, size_t len)
{
	if (len != ZID_REPORT_LEN || body[0] != 0x05 || body[1] != 0x01 || body[2] != 0x02)
		return;
	k.zid_mod = body[3];
	memcpy(k.zid_keys, body + 4, NUM_USAGES);
	send_keyboard();
}

void keys_data(uint8_t profile, const uint8_t *body, size_t len)
{
	if (profile == PROFILE_ZID)
		handle_zid(body, len);
	else if (profile == PROFILE_ZRC10)
		handle_zrc(body, len);
}

void keys_poll(void)
{
	if (k.zrc && k_uptime_get() - k.zrc_seen >= KEYS_ZRC_TIMEOUT_MS)
		zrc_release();
}

static bool zid_held(void)
{
	for (size_t i = 0; i < NUM_USAGES; i++) {
		if (k.zid_keys[i])
			return true;
	}
	return k.zid_mod != 0;
}

void keys_reset(void)
{
	zrc_release();
	if (!zid_held())
		return;
	memset(&k, 0, sizeof(k));
	send_keyboard();
}
