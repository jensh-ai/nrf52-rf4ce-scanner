/*
 * RF4CE target ("box") mode.
 *
 * Pairing as seen from the target:
 *   controller -> discovery request (broadcast, controller's long address)
 *   target     -> discovery response
 *   controller -> pair request (to the target's long address)
 *   target     -> pair response, then n + 1 key seeds (80 random bytes each)
 *   controller -> ping request, secured with the new key
 *   target     -> ping response, secured
 * Afterwards the controller sends secured data frames to the target's short
 * address. The target only mirrors what the controller asks for (vendor,
 * profiles, device type); nothing here is specific to one manufacturer.
 */

#include <errno.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/random/random.h>
#include <zephyr/sys/byteorder.h>
#include <hal/nrf_ficr.h>

#include "ccm.h"
#include "mac.h"
#include "keys.h"
#include "target.h"
#include "usb_serial.h"

#define MAX_PAIRS	TARGET_MAX_PAIRS
#define NWK_HDR_LEN	5
#define MIC_LEN		4
#define KEY_LEN		16
#define KEY_SEED_LEN	80
/*
 * Default pairing timing (target timing): retry pair response and key seeds
 * with a pause; the Horizon remote gives up about 200 ms after an
 * unacknowledged pair response.
 */
#define DEFAULT_TRIES		16
#define DEFAULT_RETRY_MS	10
#define SECURITY_LEVEL	0x05

#define NWK_DATA	1
#define NWK_CMD		2
#define NWK_VENDOR	3
#define NWK_FCF_SECURED	0x04
#define NWK_FCF_VERSION	(1 << 3)
#define NWK_FCF_BIT5	0x20

#define CMD_DISC_REQ	0x01
#define CMD_DISC_RSP	0x02
#define CMD_PAIR_REQ	0x03
#define CMD_PAIR_RSP	0x04
#define CMD_UNPAIR	0x05
#define CMD_KEY_SEED	0x06
#define CMD_PING_REQ	0x07
#define CMD_PING_RSP	0x08

#define NODE_TARGET	0x01
#define NODE_MAINS	0x02
#define NODE_SECURITY	0x04
#define NODE_CH_NORM	0x08

#define DEVICE_SET_TOP_BOX	0x09
#define DEVICE_ALL		0xff
#define PROFILE_ZRC10		0x01
#define PROFILE_ZID		0x02

/* A discovery round has ended when the controller is silent this long. */
#define ROUND_GAP_MS		3000
#define SWEEP_FOREVER_MS	(INT64_MAX / 2)

#define VENDOR_SAMSUNG		0x0003

/*
 * Discovery response user string in the GDP 2.0 layout: 8 characters + NUL,
 * 2 reserved bytes, tertiary/secondary/primary class descriptor (class 1 =
 * button press indication), discovery LQI threshold.
 */
#define GDP_USER(str)	{ str[0], str[1], str[2], str[3], str[4], str[5], str[6], str[7], \
			  0x00, 0x00, 0x00, 0x01, 0x01, 0x01, 0x00 }
#define ZRC10_CMD_DISC_REQ	0x04
#define ZRC10_CMD_DISC_RSP	0x05

/* Response variants that "target sweep" tries one discovery round each. */
static const struct {
	const char *name;
	struct target_overrides o;
} variants[] = {
	{ "caps-0f", { .has_caps = true, .caps = 0x0f } },
	{ "zrc10-only", { .num_prof = 1, .profiles = { PROFILE_ZRC10 } } },
	{ "zid-only", { .num_prof = 1, .profiles = { PROFILE_ZID } } },
	{ "zrc10-first", { .num_prof = 2, .profiles = { PROFILE_ZRC10, PROFILE_ZID } } },
	{ "caps-0f-zrc10-only", { .has_caps = true, .caps = 0x0f, .num_prof = 1,
		.profiles = { PROFILE_ZRC10 } } },
	{ "samsung-caps-0f", { .has_vendor = true, .vendor_id = VENDOR_SAMSUNG,
		.vendor_str = "SAMSUNG", .has_caps = true, .caps = 0x0f } },
	{ "user-model", { .has_user = true, .user = "SMT-G7400" } },
	{ "user-gdp-class", { .has_user = true, .user = GDP_USER("HORIZON ") } },
	{ "samsung-user-gdp-class", { .has_vendor = true, .vendor_id = VENDOR_SAMSUNG,
		.vendor_str = "SAMSUNG", .has_user = true, .user = GDP_USER("HORIZON ") } },
	{ "devtype-tv", { .has_dev_type = true, .dev_type = 0x02 } },
	{ "no-security", { .has_caps = true, .caps = 0x03 } },
	/* The Horizon remote pairs with this one (secured pairing fails). */
	{ "user-model-no-security", { .has_user = true, .user = "SMT-G7400",
		.has_caps = true, .caps = 0x03 } },
};

#define NUM_VARIANTS	ARRAY_SIZE(variants)

struct node_info {
	uint8_t node_caps;
	uint16_t vendor_id;
	uint8_t vendor_str[7];
	bool has_user;
	uint8_t user[TARGET_USER_LEN];
	uint8_t num_dev;
	uint8_t dev_types[3];
	uint8_t num_prof;
	uint8_t profiles[7];
};

struct pair {
	bool used;
	bool secured;
	bool verified;		/* ping with the new key succeeded */
	bool rx_counter_valid;
	uint8_t ieee[8];	/* controller, over-the-air order */
	uint16_t pan;		/* controller's PAN during pairing */
	uint16_t short_addr;	/* allocated to the controller */
	uint32_t rx_counter;
	uint8_t key[KEY_LEN];
};

static struct {
	bool on;
	int64_t pair_until;	/* uptime in ms, pairing allowed before */
	uint8_t channel;
	uint16_t pan;
	uint16_t short_addr;
	uint8_t ieee[8];
	uint32_t tx_counter;
	uint8_t mac_seq;
	uint8_t fcf_bit5;	/* mirrored from the controller's frames */
	struct node_info info;	/* what we announce */
	struct target_overrides ovr;	/* fixed values instead of mirroring */
	struct target_timing tm;	/* pairing pauses, tries, addresses */
	struct pair pairs[MAX_PAIRS];
	/* discovery rounds and sweep */
	int64_t last_discovery;		/* uptime in ms */
	uint32_t round_requests;	/* discovery requests in the current round */
	bool sweep;
	uint8_t sweep_step;
} t;

/* ---- helpers ------------------------------------------------------------ */

static void ieee_text(const uint8_t ieee[8], char *out)
{
	static const char hex[] = "0123456789abcdef";

	for (int i = 0; i < 8; i++) {
		out[i * 3] = hex[ieee[7 - i] >> 4];
		out[i * 3 + 1] = hex[ieee[7 - i] & 0x0f];
		out[i * 3 + 2] = i < 7 ? ':' : '\0';
	}
}

static void hex_text(const uint8_t *data, size_t len, char *out)
{
	static const char hex[] = "0123456789abcdef";

	for (size_t i = 0; i < len; i++) {
		out[i * 2] = hex[data[i] >> 4];
		out[i * 2 + 1] = hex[data[i] & 0x0f];
	}
	out[len * 2] = '\0';
}

static bool pairing_open(void)
{
	return t.pair_until && k_uptime_get() < t.pair_until;
}

static int parse_node_info(const uint8_t *p, size_t len, struct node_info *ni)
{
	size_t off = 11;
	uint8_t app;

	if (len < off)
		return -EINVAL;
	ni->node_caps = p[0];
	ni->vendor_id = sys_get_le16(p + 1);
	memcpy(ni->vendor_str, p + 3, 7);
	app = p[10];
	ni->has_user = app & 0x01;
	if (ni->has_user) {
		if (len < off + TARGET_USER_LEN)
			return -EINVAL;
		memcpy(ni->user, p + off, TARGET_USER_LEN);
		off += TARGET_USER_LEN;
	}
	ni->num_dev = (app >> 1) & 0x03;
	ni->num_prof = (app >> 4) & 0x07;
	if (len < off + ni->num_dev + ni->num_prof)
		return -EINVAL;
	memcpy(ni->dev_types, p + off, ni->num_dev);
	off += ni->num_dev;
	memcpy(ni->profiles, p + off, ni->num_prof);
	off += ni->num_prof;
	return (int)off;
}

static size_t put_node_info(uint8_t *p, const struct node_info *ni)
{
	size_t off = 11;

	p[0] = ni->node_caps;
	sys_put_le16(ni->vendor_id, p + 1);
	memcpy(p + 3, ni->vendor_str, 7);
	p[10] = (ni->has_user ? 0x01 : 0) | (ni->num_dev << 1) | (ni->num_prof << 4);
	if (ni->has_user) {
		memcpy(p + off, ni->user, TARGET_USER_LEN);
		off += TARGET_USER_LEN;
	}
	memcpy(p + off, ni->dev_types, ni->num_dev);
	off += ni->num_dev;
	memcpy(p + off, ni->profiles, ni->num_prof);
	return off + ni->num_prof;
}

/*
 * Take vendor, profiles and device type from the controller's request,
 * unless fixed with target_set_overrides().
 */
static void mirror_info(const struct node_info *req, uint8_t requested_type)
{
	const struct target_overrides *o = &t.ovr;
	struct node_info *ni = &t.info;

	ni->node_caps = o->has_caps ? o->caps :
		NODE_TARGET | NODE_MAINS | (req->node_caps & NODE_SECURITY);
	ni->vendor_id = o->has_vendor ? o->vendor_id : req->vendor_id;
	memcpy(ni->vendor_str, o->has_vendor ? o->vendor_str : req->vendor_str, 7);
	ni->has_user = o->has_user;
	memcpy(ni->user, o->user, TARGET_USER_LEN);
	ni->num_dev = 1;
	if (o->has_dev_type)
		ni->dev_types[0] = o->dev_type;
	else
		ni->dev_types[0] = requested_type == DEVICE_ALL ? DEVICE_SET_TOP_BOX : requested_type;
	ni->num_prof = o->num_prof ? o->num_prof : req->num_prof;
	memcpy(ni->profiles, o->num_prof ? o->profiles : req->profiles, ni->num_prof);
	if (!ni->num_prof) {
		ni->num_prof = 1;
		ni->profiles[0] = PROFILE_ZRC10;
	}
}

static struct pair *find_by_ieee(const uint8_t ieee[8])
{
	for (int i = 0; i < MAX_PAIRS; i++) {
		if (t.pairs[i].used && !memcmp(t.pairs[i].ieee, ieee, 8))
			return &t.pairs[i];
	}
	return NULL;
}

static struct pair *find_by_src(const struct mac_addr *src)
{
	if (src->mode == MAC_ADDR_LONG)
		return find_by_ieee(src->ieee);
	for (int i = 0; i < MAX_PAIRS; i++) {
		if (t.pairs[i].used && t.pairs[i].short_addr == src->short_addr)
			return &t.pairs[i];
	}
	return NULL;
}

static struct pair *alloc_pair(const uint8_t ieee[8])
{
	struct pair *p = find_by_ieee(ieee);

	for (int i = 0; !p && i < MAX_PAIRS; i++) {
		if (!t.pairs[i].used)
			p = &t.pairs[i];
	}
	if (!p)
		p = &t.pairs[0];	/* table full: replace the oldest slot */
	memset(p, 0, sizeof(*p));
	p->used = true;
	memcpy(p->ieee, ieee, 8);
	p->short_addr = t.tm.alloc_addr ? t.tm.alloc_addr : 0x0001 + (uint16_t)(p - t.pairs);
	return p;
}

/* ---- transmit ----------------------------------------------------------- */

/*
 * Send a NWK frame. dst decides the addressing: long during pairing, short
 * afterwards. With pair set, the payload is secured with its key.
 */
static int send_nwk_ar(const struct mac_addr *dst, uint8_t type, int profile,
	const uint8_t *body, size_t len, const struct pair *pair, bool ack)
{
	uint8_t psdu[RADIO_PSDU_MAX];
	char text[2 * RADIO_PSDU_MAX + 1];
	struct mac_addr src = { .mode = dst->mode, .pan = t.pan, .short_addr = t.short_addr };
	uint8_t nonce[CCM_NONCE_LEN];
	uint8_t aad[1 + 4 + 8];
	uint8_t *nwk;
	size_t off;
	int err;

	memcpy(src.ieee, t.ieee, 8);
	off = mac_build_header(psdu, t.mac_seq++, ack, dst, &src);
	nwk = psdu + off;
	nwk[0] = type | NWK_FCF_VERSION | t.fcf_bit5 | (pair ? NWK_FCF_SECURED : 0);
	sys_put_le32(t.tx_counter++, nwk + 1);
	off += NWK_HDR_LEN;
	if (profile >= 0)
		psdu[off++] = (uint8_t)profile;
	if (off + len + (pair ? MIC_LEN : 0) > RADIO_PSDU_MAX - 2)
		return -EMSGSIZE;
	memcpy(psdu + off, body, len);

	if (pair) {
		memcpy(nonce, t.ieee, 8);
		memcpy(nonce + 8, nwk + 1, 4);
		nonce[12] = SECURITY_LEVEL;
		aad[0] = nwk[0];
		memcpy(aad + 1, nwk + 1, 4);
		memcpy(aad + 5, pair->ieee, 8);
		ccm_encrypt(pair->key, nonce, aad, sizeof(aad), psdu + off, len, MIC_LEN);
		len += MIC_LEN;
	}
	off += len;

	err = radio_tx(psdu, off);
	hex_text(psdu, off, text);
	usb_serial_printf("# tx %s err=%d", text, err);
	return err;
}

static int send_nwk(const struct mac_addr *dst, uint8_t type, int profile,
	const uint8_t *body, size_t len, const struct pair *pair)
{
	return send_nwk_ar(dst, type, profile, body, len, pair, true);
}

/*
 * Send a NWK command, retrying with a pause until it is sent (and, with
 * ack, acknowledged). fcf_extra goes into the NWK frame control field.
 */
static int send_cmd_retry(const struct mac_addr *dst, uint8_t fcf_extra,
	const uint8_t *body, size_t len, bool ack)
{
	int err = -EIO;

	for (int try = 0; try < MAX(t.tm.tries, 1); try++) {
		if (try)
			k_msleep(t.tm.retry_ms);
		err = send_nwk_ar(dst, NWK_CMD | fcf_extra, -1, body, len, NULL, ack);
		if (!err)
			break;
	}
	return err;
}

/*
 * Send a key seed with acknowledgement. With seed_hop, a retry goes out on
 * the next of channels 15, 20 and 25; the channel that gets an
 * acknowledgement becomes the own channel.
 */
static int send_seed(const struct mac_addr *dst, const uint8_t *body, size_t len, int seq)
{
	static const uint8_t hop[] = { 15, 20, 25 };
	uint8_t ch = t.channel;
	int err = -EIO;

	for (int try = 0; try < MAX(t.tm.tries, 1); try++) {
		if (try) {
			k_msleep(t.tm.retry_ms);
			if (t.tm.seed_hop) {
				ch = hop[try % ARRAY_SIZE(hop)];
				radio_set_channel(ch);
			}
		}
		err = send_nwk_ar(dst, NWK_CMD, -1, body, len, NULL, true);
		if (!err)
			break;
	}
	if (!err && ch != t.channel) {
		t.channel = ch;
		usb_serial_printf("# target channel=%u seed=%d", ch, seq);
	} else if (ch != t.channel) {
		radio_set_channel(t.channel);
	}
	return err;
}

/* NWK channel designator (frame control bits 6-7) for the own channel. */
static uint8_t channel_designator(void)
{
	switch (t.channel) {
	case 15:
		return 1 << 6;
	case 20:
		return 2 << 6;
	case 25:
		return 3 << 6;
	default:
		return 0;
	}
}

static struct mac_addr long_dst(const uint8_t ieee[8], uint16_t pan)
{
	struct mac_addr a = { .mode = MAC_ADDR_LONG, .pan = pan };

	memcpy(a.ieee, ieee, 8);
	return a;
}

static struct mac_addr short_dst(const struct pair *p)
{
	struct mac_addr a = { .mode = MAC_ADDR_SHORT, .pan = t.pan, .short_addr = p->short_addr };

	return a;
}

/* ---- pairing ------------------------------------------------------------ */

static void handle_discovery(const struct mac_frame *f, const uint8_t *body, size_t len, uint8_t lqi)
{
	struct node_info req;
	struct mac_addr dst;
	char ieee[24];
	uint8_t rsp[32];
	size_t n = 0;
	int used;
	int err;

	if (f->src.mode != MAC_ADDR_LONG)
		return;
	t.last_discovery = k_uptime_get();
	t.round_requests++;
	if (!pairing_open())
		return;
	used = parse_node_info(body + 1, len - 1, &req);
	if (used < 0 || (size_t)used + 2 > len)
		return;
	mirror_info(&req, body[1 + used]);

	rsp[n++] = CMD_DISC_RSP;
	rsp[n++] = 0x00;	/* status: success */
	n += put_node_info(rsp + n, &t.info);
	rsp[n++] = lqi;

	dst = long_dst(f->src.ieee, f->src.pan);
	err = send_nwk(&dst, NWK_CMD, -1, rsp, n, NULL);
	ieee_text(f->src.ieee, ieee);
	usb_serial_printf("# target discovery from=%s pan=0x%04x vendor=0x%04x security=%u profiles=%u requested=0x%02x response=%d",
		ieee, f->src.pan, req.vendor_id, !!(req.node_caps & NODE_SECURITY), req.num_prof,
		body[1 + used], err);
}

static void fold_key(const uint8_t seeds[KEY_SEED_LEN], uint8_t key[KEY_LEN])
{
	memset(key, 0, KEY_LEN);
	for (int i = 0; i < KEY_SEED_LEN; i++)
		key[i % KEY_LEN] ^= seeds[i];
}

const char *const target_seed_names[TARGET_SEEDS_NUM] = { "long", "long-own", "short" };

static struct mac_addr seed_dst(const struct pair *p, uint8_t mode)
{
	if (mode == TARGET_SEEDS_SHORT)
		return short_dst(p);
	return long_dst(p->ieee, mode == TARGET_SEEDS_LONG_OWN ? t.pan : p->pan);
}

/* Send count key seeds; a seed is accepted once acknowledged. */
static int send_key_seeds(struct pair *p, uint8_t count)
{
	struct mac_addr dst;
	uint8_t acc[KEY_SEED_LEN] = { 0 };
	uint8_t body[2 + KEY_SEED_LEN];
	int err = -EIO;

	for (int seq = 0; seq < count; seq++) {
		body[0] = CMD_KEY_SEED;
		body[1] = (uint8_t)seq;
		k_msleep(seq ? t.tm.gap_ms : t.tm.first_ms);
		/* Same content on every try: the remote may have got a seed whose ACK was lost. */
		sys_rand_get(body + 2, KEY_SEED_LEN);
		dst = seed_dst(p, seq ? t.tm.seed_addr : t.tm.seed_addr0);
		if (t.tm.seed_noack)
			err = send_cmd_retry(&dst, 0, body, sizeof(body), false);
		else
			err = send_seed(&dst, body, sizeof(body), seq);
		if (err)
			return err;
		for (int i = 0; i < KEY_SEED_LEN; i++)
			acc[i] ^= body[2 + i];
	}
	fold_key(acc, p->key);
	return 0;
}

static void report_pair(const struct pair *p)
{
	char ctrl[24];
	char self[24];
	char key[2 * KEY_LEN + 1];

	ieee_text(p->ieee, ctrl);
	ieee_text(t.ieee, self);
	hex_text(p->key, KEY_LEN, key);
	usb_serial_printf("# target paired controller=%s target=%s short=0x%04x pan=0x%04x secured=%u verified=%u key=%s",
		ctrl, self, p->short_addr, t.pan, p->secured, p->verified, p->secured ? key : "-");
}

static void handle_pair_request(const struct mac_frame *f, const uint8_t *body, size_t len)
{
	struct node_info req;
	struct mac_addr dst;
	struct pair *p;
	uint8_t rsp[40];
	size_t n = 0;
	int used;
	int err;

	if (!pairing_open() || f->src.mode != MAC_ADDR_LONG || f->dst.mode != MAC_ADDR_LONG ||
	    memcmp(f->dst.ieee, t.ieee, 8))
		return;
	if (len < 3)
		return;
	used = parse_node_info(body + 3, len - 3, &req);
	if (used < 0 || (size_t)used + 4 > len)
		return;
	if (!t.info.num_prof)
		mirror_info(&req, DEVICE_ALL);
	if (t.sweep) {
		usb_serial_printf("# target sweep hit step=%u name=%s", t.sweep_step,
			variants[t.sweep_step].name);
		t.sweep = false;
	}

	p = alloc_pair(f->src.ieee);
	p->pan = f->src.pan;
	p->secured = (req.node_caps & NODE_SECURITY) && (t.info.node_caps & NODE_SECURITY);

	rsp[n++] = CMD_PAIR_RSP;
	rsp[n++] = 0x00;	/* status: success */
	sys_put_le16(p->short_addr, rsp + n);
	n += 2;
	sys_put_le16(t.short_addr, rsp + n);
	n += 2;
	n += put_node_info(rsp + n, &t.info);

	dst = long_dst(f->src.ieee, f->src.pan);
	k_msleep(t.tm.rsp_ms);
	if (t.tm.power != TARGET_POWER_DEFAULT)
		radio_set_tx_power(t.tm.power);
	/* The pair response names the target's base channel (spec 3.3.4.1). */
	err = send_cmd_retry(&dst, channel_designator(), rsp, n, true);
	if (err)
		usb_serial_printf("# target pair response not acknowledged: %d", err);
	if (!err && p->secured) {
		/* Key exchange transfer count n means n + 1 seeds. */
		err = send_key_seeds(p, body[3 + used] + 1);
		if (err)
			usb_serial_printf("# target key seeds failed: %d", err);
	}
	if (t.tm.power != TARGET_POWER_DEFAULT)
		radio_set_tx_power(TARGET_POWER_NORMAL);
	if (err) {
		p->used = false;
		return;
	}
	report_pair(p);
	target_state_changed();
}

/* ---- paired operation --------------------------------------------------- */

/* Report a data or vendor frame body from a paired controller. */
static void report_data(const struct pair *p, const uint8_t *nwk, const uint8_t *body,
	size_t len, bool secured)
{
	uint8_t type = nwk[0] & 0x03;
	char text[2 * RADIO_PSDU_MAX + 1];
	char vendor[16] = "";

	if (type == NWK_VENDOR)
		snprintk(vendor, sizeof(vendor), " vendor=0x%04x", sys_get_le16(nwk + 6));
	hex_text(body, len, text);
	usb_serial_printf("# target data short=0x%04x type=%u profile=0x%02x counter=%u payload=%s secured=%u%s",
		p->short_addr, type, nwk[5], sys_get_le32(nwk + 1), text, secured, vendor);
	if (type == NWK_DATA)
		keys_data(nwk[5], body, len);
}

/* Unsecured data or vendor frame from a controller paired without security. */
static void handle_plain(const struct mac_frame *f, const uint8_t *nwk, size_t len)
{
	uint8_t type = nwk[0] & 0x03;
	size_t hdr = NWK_HDR_LEN + 1 + (type == NWK_VENDOR ? 2 : 0);
	uint32_t counter = sys_get_le32(nwk + 1);
	struct pair *p = find_by_src(&f->src);

	if (!p || p->secured || len < hdr)
		return;
	if (p->rx_counter_valid && counter <= p->rx_counter)
		return;	/* repetition of a frame already handled */
	p->rx_counter = counter;
	p->rx_counter_valid = true;
	report_data(p, nwk, nwk + hdr, len - hdr, false);
}

static void handle_secured(const struct mac_frame *f, const uint8_t *nwk, size_t len)
{
	uint8_t type = nwk[0] & 0x03;
	size_t hdr = NWK_HDR_LEN + (type == NWK_DATA ? 1 : 0) + (type == NWK_VENDOR ? 3 : 0);
	uint32_t counter = sys_get_le32(nwk + 1);
	uint8_t nonce[CCM_NONCE_LEN];
	uint8_t aad[1 + 4 + 8];
	uint8_t plain[RADIO_PSDU_MAX];
	struct pair *p = find_by_src(&f->src);
	size_t plen;

	if (!p || !p->secured || len < hdr + MIC_LEN)
		return;
	if (p->rx_counter_valid && counter <= p->rx_counter)
		return;	/* repetition of a frame already handled */

	plen = len - hdr - MIC_LEN;
	memcpy(plain, nwk + hdr, plen + MIC_LEN);
	memcpy(nonce, p->ieee, 8);
	memcpy(nonce + 8, nwk + 1, 4);
	nonce[12] = SECURITY_LEVEL;
	aad[0] = nwk[0];
	memcpy(aad + 1, nwk + 1, 4);
	memcpy(aad + 5, t.ieee, 8);
	if (!ccm_decrypt(p->key, nonce, aad, sizeof(aad), plain, plen, MIC_LEN)) {
		usb_serial_printf("# target mic error short=0x%04x counter=%u", p->short_addr, counter);
		return;
	}
	p->rx_counter = counter;
	p->rx_counter_valid = true;

	if (type == NWK_CMD && plen >= 6 && plain[0] == CMD_PING_REQ) {
		struct mac_addr dst = short_dst(p);
		uint8_t rsp[6];

		memcpy(rsp, plain, sizeof(rsp));
		rsp[0] = CMD_PING_RSP;
		if (f->src.mode == MAC_ADDR_LONG)
			dst = long_dst(p->ieee, f->src.pan);
		send_nwk(&dst, NWK_CMD, -1, rsp, sizeof(rsp), p);
		if (!p->verified) {
			p->verified = true;
			report_pair(p);
			target_state_changed();
		}
		return;
	}

	report_data(p, nwk, plain, plen, true);

	/* ZRC 1.0 command discovery: claim support for every command. */
	if (type == NWK_DATA && nwk[5] == PROFILE_ZRC10 && plen >= 1 &&
	    (plain[0] & 0x0f) == ZRC10_CMD_DISC_REQ) {
		struct mac_addr dst = short_dst(p);
		uint8_t rsp[2 + 32];

		rsp[0] = ZRC10_CMD_DISC_RSP;
		rsp[1] = 0x00;
		memset(rsp + 2, 0xff, 32);
		send_nwk(&dst, NWK_DATA, PROFILE_ZRC10, rsp, sizeof(rsp), p);
	}
}

void target_handle(const struct rx_frame *rx)
{
	struct mac_frame f;
	const uint8_t *nwk;

	if (!t.on || mac_parse(rx->psdu, rx->len, &f) || f.type != MAC_FRAME_DATA)
		return;
	if (f.payload_len < NWK_HDR_LEN + 1)
		return;
	nwk = f.payload;
	if (((nwk[0] >> 3) & 0x03) != 1)
		return;	/* not RF4CE */

	if (nwk[0] & NWK_FCF_SECURED) {
		handle_secured(&f, nwk, f.payload_len);
		return;
	}
	if ((nwk[0] & 0x03) == NWK_DATA || (nwk[0] & 0x03) == NWK_VENDOR) {
		handle_plain(&f, nwk, f.payload_len);
		return;
	}
	if ((nwk[0] & 0x03) != NWK_CMD)
		return;

	t.fcf_bit5 = nwk[0] & NWK_FCF_BIT5;
	switch (nwk[NWK_HDR_LEN]) {
	case CMD_DISC_REQ:
		handle_discovery(&f, nwk + NWK_HDR_LEN, f.payload_len - NWK_HDR_LEN, rx->lqi);
		break;
	case CMD_PAIR_REQ:
		handle_pair_request(&f, nwk + NWK_HDR_LEN, f.payload_len - NWK_HDR_LEN);
		break;
	case CMD_UNPAIR: {
		struct pair *p = find_by_src(&f.src);

		if (p) {
			usb_serial_printf("# target unpaired short=0x%04x", p->short_addr);
			p->used = false;
			target_state_changed();
		}
		break;
	}
	default:
		break;
	}
}

/* ---- control ------------------------------------------------------------ */

int target_on(uint8_t channel)
{
	int err = radio_set_channel(channel);

	if (err)
		return err;
	err = radio_set_identity(t.pan, t.short_addr, t.ieee, true);
	if (err)
		return err;
	t.channel = channel;
	t.on = true;
	target_state_changed();
	return 0;
}

void target_off(void)
{
	t.sweep = false;
	radio_set_identity(t.pan, t.short_addr, t.ieee, false);
	t.on = false;
	t.pair_until = 0;
	keys_reset();
	target_state_changed();
}

bool target_is_on(void)
{
	return t.on;
}

void target_open_pairing(uint32_t seconds)
{
	t.pair_until = k_uptime_get() + (int64_t)seconds * 1000;
}

/* ---- sweep -------------------------------------------------------------- */

static void sweep_apply(void)
{
	t.ovr = variants[t.sweep_step].o;
	t.info.num_prof = 0;	/* re-mirror on the next request */
	t.pair_until = k_uptime_get() + SWEEP_FOREVER_MS;
	usb_serial_printf("# target sweep step=%u of=%u name=%s", t.sweep_step,
		(unsigned int)NUM_VARIANTS, variants[t.sweep_step].name);
}

int target_sweep(uint8_t start)
{
	if (!t.on)
		return -EAGAIN;
	if (start >= NUM_VARIANTS)
		return -EINVAL;
	t.sweep = true;
	t.sweep_step = start;
	sweep_apply();
	return 0;
}

void target_sweep_stop(void)
{
	t.sweep = false;
	t.pair_until = 0;
}

void target_poll(void)
{
	keys_poll();
	if (!t.on || !t.round_requests || k_uptime_get() - t.last_discovery < ROUND_GAP_MS)
		return;

	usb_serial_printf("# target round end requests=%u", t.round_requests);
	t.round_requests = 0;
	if (!t.sweep)
		return;
	if ((size_t)t.sweep_step + 1 >= NUM_VARIANTS) {
		usb_serial_printf("# target sweep done");
		target_sweep_stop();
		return;
	}
	t.sweep_step++;
	sweep_apply();
}

void target_set_overrides(const struct target_overrides *o)
{
	t.ovr = *o;
	target_state_changed();
}

void target_get_overrides(struct target_overrides *o)
{
	*o = t.ovr;
}

void target_export(struct target_saved *s)
{
	memset(s, 0, sizeof(*s));
	s->version = TARGET_SAVED_VERSION;
	s->on = t.on;
	s->channel = t.channel;
	s->tx_counter = t.tx_counter;
	s->ovr = t.ovr;
	for (int i = 0; i < MAX_PAIRS; i++) {
		const struct pair *p = &t.pairs[i];
		struct target_saved_pair *sp = &s->pairs[s->num_pairs];

		if (!p->used)
			continue;
		memcpy(sp->ieee, p->ieee, 8);
		sp->pan = p->pan;
		sp->short_addr = p->short_addr;
		sp->secured = p->secured;
		sp->verified = p->verified;
		memcpy(sp->key, p->key, KEY_LEN);
		s->num_pairs++;
	}
}

int target_import(const struct target_saved *s)
{
	if (s->version != TARGET_SAVED_VERSION || s->num_pairs > MAX_PAIRS)
		return -EINVAL;
	t.ovr = s->ovr;
	/* Frames sent before the reset may have used counters up to here. */
	t.tx_counter = s->tx_counter + 0x10000;
	memset(t.pairs, 0, sizeof(t.pairs));
	for (int i = 0; i < s->num_pairs; i++) {
		const struct target_saved_pair *sp = &s->pairs[i];
		struct pair *p = &t.pairs[i];

		p->used = true;
		memcpy(p->ieee, sp->ieee, 8);
		p->pan = sp->pan;
		p->short_addr = sp->short_addr;
		p->secured = sp->secured;
		p->verified = sp->verified;
		memcpy(p->key, sp->key, KEY_LEN);
	}
	return s->on ? target_on(s->channel) : 0;
}

void target_set_timing(const struct target_timing *tm)
{
	t.tm = *tm;
}

void target_get_timing(struct target_timing *tm)
{
	*tm = t.tm;
}

int target_set_short(uint16_t short_addr)
{
	t.short_addr = short_addr;
	return t.on ? radio_set_identity(t.pan, t.short_addr, t.ieee, true) : 0;
}

void target_forget(void)
{
	memset(t.pairs, 0, sizeof(t.pairs));
	target_state_changed();
}

void target_report(void)
{
	char ieee[24];
	int64_t left = t.pair_until - k_uptime_get();

	const struct target_overrides *o = &t.ovr;
	char user[2 * TARGET_USER_LEN + 1];
	char vstr[8];

	ieee_text(t.ieee, ieee);
	usb_serial_printf("# target on=%u channel=%u pan=0x%04x short=0x%04x ieee=%s pairing=%u",
		t.on, t.channel, t.pan, t.short_addr, ieee,
		(unsigned int)(pairing_open() ? MIN((left + 999) / 1000, 99999) : 0));
	char vendor[16] = "auto";
	char caps[8] = "auto";
	char dev[8] = "auto";
	char prof[2 * 7 + 1] = "auto";
	char alloc[8] = "auto";
	char power[8] = "default";

	if (o->has_vendor) {
		memcpy(vstr, o->vendor_str, 7);
		vstr[7] = '\0';
		snprintk(vendor, sizeof(vendor), "0x%04x:%s", o->vendor_id, vstr);
	}
	if (o->has_caps)
		snprintk(caps, sizeof(caps), "0x%02x", o->caps);
	if (o->has_dev_type)
		snprintk(dev, sizeof(dev), "0x%02x", o->dev_type);
	if (o->num_prof)
		hex_text(o->profiles, o->num_prof, prof);
	if (o->has_user)
		hex_text(o->user, TARGET_USER_LEN, user);
	usb_serial_printf("# target response vendor=%s caps=%s devtype=%s profiles=%s user=%s",
		vendor, caps, dev, prof, o->has_user ? user : "-");
	if (t.tm.alloc_addr)
		snprintk(alloc, sizeof(alloc), "0x%04x", t.tm.alloc_addr);
	if (t.tm.power != TARGET_POWER_DEFAULT)
		snprintk(power, sizeof(power), "%d", t.tm.power);
	usb_serial_printf("# target timing rsp=%u first=%u gap=%u tries=%u retry=%u alloc=%s seeds=%s,%s seedack=%s seedhop=%s power=%s",
		t.tm.rsp_ms, t.tm.first_ms, t.tm.gap_ms, t.tm.tries, t.tm.retry_ms, alloc,
		target_seed_names[t.tm.seed_addr0 % TARGET_SEEDS_NUM],
		target_seed_names[t.tm.seed_addr % TARGET_SEEDS_NUM], t.tm.seed_noack ? "off" : "on",
		t.tm.seed_hop ? "on" : "off", power);
	if (t.sweep)
		usb_serial_printf("# target sweep step=%u of=%u name=%s", t.sweep_step,
			(unsigned int)NUM_VARIANTS, variants[t.sweep_step].name);
	for (int i = 0; i < MAX_PAIRS; i++) {
		if (t.pairs[i].used)
			report_pair(&t.pairs[i]);
	}
}

void target_init(void)
{
	uint32_t id0 = nrf_ficr_deviceid_get(NRF_FICR, 0);
	uint32_t id1 = nrf_ficr_deviceid_get(NRF_FICR, 1);

	/* EUI-64 from the chip ID, stored in over-the-air order. */
	sys_put_le32(id0, t.ieee);
	t.ieee[4] = id1 & 0xff;
	t.ieee[5] = 0x36;
	t.ieee[6] = 0xce;
	t.ieee[7] = 0xf4;
	t.pan = (uint16_t)((id1 >> 8) & 0x7fff) | 0x0100;
	t.short_addr = 0x0000;
	t.tm.tries = DEFAULT_TRIES;
	t.tm.retry_ms = DEFAULT_RETRY_MS;
	t.tm.power = TARGET_POWER_DEFAULT;
	sys_rand_get(&t.tx_counter, sizeof(t.tx_counter));
	t.tx_counter &= 0x00ffffff;
}
