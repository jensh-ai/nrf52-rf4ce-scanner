/*
 * RF4CE / IEEE 802.15.4 scanner for the nice!nano (nRF52840).
 *
 * Every received frame goes to the host as one text line over USB CDC ACM,
 * commands come back the same way. The protocol is described in
 * docs/protocol.md.
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/reboot.h>
#include <hal/nrf_power.h>

#include "hid.h"
#include "led.h"
#include "radio.h"
#include "store.h"
#include "target.h"
#include "usb_serial.h"

#define VERSION		"1.8.0"
#define DEFAULT_DWELL_MS	300
#define DEFAULT_TARGET_CHANNEL	15
#define DEFAULT_PAIR_SECONDS	60
#define POLL_MS		10
#define FRAMES_PER_LOOP	16
#define LINE_MAX	64
/* "psdu: " + 2 * 127 hex digits + metadata */
#define FRAME_LINE_MAX	(6 + 2 * RADIO_PSDU_MAX + 80)

#define UF2_MAGIC	0x57	/* Adafruit nRF52 bootloader: start in UF2 mode */
#define DBL_RESET_MEM	((volatile uint32_t *)0x20007F7CUL)
#define DBL_RESET_MAGIC	0x5A1AD5UL

static uint32_t overflow;	/* frames lost because the host did not read */

#define reply usb_serial_printf

static void report_status(void)
{
	struct radio_status st;

	radio_get_status(&st);
	reply("# status channel=%u scan=%u running=%u received=%u dropped=%u overflow=%u",
		st.channel, st.dwell_ms, st.running, st.received, st.dropped + overflow, overflow);
}

static void send_frame(const struct rx_frame *f)
{
	static const char hex[] = "0123456789abcdef";
	char line[FRAME_LINE_MAX];
	size_t n = 0;
	int m;

	memcpy(line, "psdu: ", 6);
	n = 6;
	for (size_t i = 0; i < f->len; i++) {
		line[n++] = hex[f->psdu[i] >> 4];
		line[n++] = hex[f->psdu[i] & 0x0f];
	}
	m = snprintk(line + n, sizeof(line) - n, " power: %d lqi: %u time: %llu channel: %u\n",
		f->rssi, f->lqi, f->time_us, f->channel);
	if (m < 0 || (size_t)m >= sizeof(line) - n)
		return;
	n += (size_t)m;

	if (!usb_serial_write(line, n))
		overflow++;
}

/*
 * Reboot into the Adafruit bootloader in UF2 mode. It checks GPREGRET after
 * a soft reset (0x57 UF2); the double-reset marker in RAM is a second way
 * in, also understood by older versions.
 */
static void enter_bootloader(void)
{
	radio_stop();
	k_msleep(200);	/* let the host finish its USB requests */
	*DBL_RESET_MEM = DBL_RESET_MAGIC;
	nrf_power_gpregret_set(NRF_POWER, 0, UF2_MAGIC);
	sys_reboot(SYS_REBOOT_COLD);
}

static bool parse_uint(const char *s, unsigned long *value)
{
	char *end;

	if (!s || !*s)
		return false;
	*value = strtoul(s, &end, 10);
	return *end == '\0';
}

/* Split off the first word: returns it and moves *rest past it. */
static char *next_word(char **rest)
{
	char *s = *rest;
	char *word;

	while (*s == ' ' || *s == '\t')
		s++;
	if (!*s)
		return NULL;
	word = s;
	while (*s && *s != ' ' && *s != '\t')
		s++;
	if (*s)
		*s++ = '\0';
	*rest = s;
	return word;
}

static bool parse_hex(const char *s, unsigned long *value)
{
	char *end;

	if (!s || !*s)
		return false;
	*value = strtoul(s, &end, 16);
	return *end == '\0';
}

/* Hex digits (optionally 0x-prefixed) into bytes; returns the count or -1. */
static int parse_hex_bytes(const char *s, uint8_t *out, size_t max)
{
	size_t n = 0;
	char pair[3] = { 0 };
	unsigned long v;

	if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
		s += 2;
	while (s[0] && s[1]) {
		if (n == max)
			return -1;
		pair[0] = s[0];
		pair[1] = s[1];
		if (!parse_hex(pair, &v))
			return -1;
		out[n++] = (uint8_t)v;
		s += 2;
	}
	return *s ? -1 : (int)n;
}

static bool is_auto(const char *arg)
{
	return arg && !strcmp(arg, "auto");
}

/* target vendor|user|userhex|caps|devtype|profiles ...: response overrides */
static bool handle_override(const char *sub, char *arg, char *rest)
{
	struct target_overrides o;
	unsigned long value;
	int n;

	target_get_overrides(&o);
	if (!strcmp(sub, "vendor")) {
		char *name = next_word(&rest);

		if (is_auto(arg)) {
			o.has_vendor = false;
		} else if (parse_hex(arg, &value) && value <= 0xffff) {
			o.has_vendor = true;
			o.vendor_id = (uint16_t)value;
			memset(o.vendor_str, 0, sizeof(o.vendor_str));
			if (name)
				memcpy(o.vendor_str, name, MIN(strlen(name), sizeof(o.vendor_str)));
		} else {
			reply("# error target vendor <hex id> [string] | auto");
			return true;
		}
	} else if (!strcmp(sub, "user")) {
		if (!arg || !strcmp(arg, "-")) {
			o.has_user = false;
		} else {
			o.has_user = true;
			memset(o.user, 0, sizeof(o.user));
			memcpy(o.user, arg, MIN(strlen(arg), sizeof(o.user)));
		}
	} else if (!strcmp(sub, "userhex")) {
		memset(o.user, 0, sizeof(o.user));
		if (!arg || parse_hex_bytes(arg, o.user, sizeof(o.user)) < 0) {
			reply("# error target userhex <up to 15 bytes hex>");
			return true;
		}
		o.has_user = true;
	} else if (!strcmp(sub, "caps") || !strcmp(sub, "devtype")) {
		bool caps = !strcmp(sub, "caps");
		bool fixed = !is_auto(arg);

		if (fixed && !(parse_hex(arg, &value) && value <= 0xff)) {
			reply("# error target %s <hex> | auto", sub);
			return true;
		}
		if (caps) {
			o.has_caps = fixed;
			o.caps = fixed ? (uint8_t)value : 0;
		} else {
			o.has_dev_type = fixed;
			o.dev_type = fixed ? (uint8_t)value : 0;
		}
	} else if (!strcmp(sub, "profiles")) {
		if (is_auto(arg)) {
			o.num_prof = 0;
		} else {
			n = arg ? parse_hex_bytes(arg, o.profiles, sizeof(o.profiles)) : -1;
			if (n <= 0) {
				reply("# error target profiles <hex bytes, e.g. 0201> | auto");
				return true;
			}
			o.num_prof = (uint8_t)n;
		}
	} else {
		return false;
	}
	target_set_overrides(&o);
	reply("# ok target %s", sub);
	target_report();
	return true;
}

/* target timing <rsp_ms> <first_ms> <gap_ms> [tries] [retry_ms] */
static void handle_timing(char *arg, char *rest)
{
	static const unsigned long max[] = { 5000, 5000, 5000, 255, 5000 };
	unsigned long v[ARRAY_SIZE(max)];
	struct target_timing tm;
	size_t n = 0;

	target_get_timing(&tm);
	v[3] = tm.tries;
	v[4] = tm.retry_ms;
	for (; arg && n < ARRAY_SIZE(v); arg = next_word(&rest), n++) {
		if (!parse_uint(arg, &v[n]) || v[n] > max[n])
			break;
	}
	if (n < 3 || arg || v[3] < 1) {
		reply("# error target timing <rsp_ms> <first_ms> <gap_ms> [tries 1-255] [retry_ms]");
		return;
	}
	tm.rsp_ms = (uint16_t)v[0];
	tm.first_ms = (uint16_t)v[1];
	tm.gap_ms = (uint16_t)v[2];
	tm.tries = (uint8_t)v[3];
	tm.retry_ms = (uint16_t)v[4];
	target_set_timing(&tm);
	reply("# ok target timing");
	target_report();
}

/* target addr <own hex> [<allocated hex> | auto] */
static void handle_addr(char *arg, char *rest)
{
	char *alloc = next_word(&rest);
	struct target_timing tm;
	unsigned long own;
	unsigned long a = 0;
	int err;

	if (!parse_hex(arg, &own) || own > 0xfffd ||
	    (alloc && !is_auto(alloc) && (!parse_hex(alloc, &a) || !a || a > 0xfffd))) {
		reply("# error target addr <own hex> [<allocated hex> | auto]");
		return;
	}
	if (alloc) {
		target_get_timing(&tm);
		tm.alloc_addr = (uint16_t)a;
		target_set_timing(&tm);
	}
	err = target_set_short((uint16_t)own);
	if (err) {
		reply("# error target addr: %d", err);
		return;
	}
	reply("# ok target addr");
	target_report();
}

static int seed_mode(const char *arg)
{
	for (int i = 0; arg && i < TARGET_SEEDS_NUM; i++) {
		if (!strcmp(arg, target_seed_names[i]))
			return i;
	}
	return -1;
}

/* target seeds <seed 0> [<other seeds>]: key seed addressing */
static void handle_seeds(char *arg, char *rest)
{
	char *other = next_word(&rest);
	int first = seed_mode(arg);
	int later = other ? seed_mode(other) : first;
	struct target_timing tm;

	if (first < 0 || later < 0 || next_word(&rest)) {
		reply("# error target seeds <long|long-own|short> [<long|long-own|short>]");
		return;
	}
	target_get_timing(&tm);
	tm.seed_addr0 = (uint8_t)first;
	tm.seed_addr = (uint8_t)later;
	target_set_timing(&tm);
	reply("# ok target seeds");
	target_report();
}

/* target seedack|seedhop on|off */
static void handle_seed_flag(const char *sub, const char *arg)
{
	struct target_timing tm;
	bool on;

	if (!arg || (strcmp(arg, "on") && strcmp(arg, "off"))) {
		reply("# error target %s on | off", sub);
		return;
	}
	on = !strcmp(arg, "on");
	target_get_timing(&tm);
	if (!strcmp(sub, "seedack"))
		tm.seed_noack = !on;
	else
		tm.seed_hop = on;
	target_set_timing(&tm);
	reply("# ok target %s %s", sub, arg);
	target_report();
}

/* target preset horizon | none: response overrides for a known remote */
static void handle_preset(const char *arg)
{
	static const char horizon_user[TARGET_USER_LEN] = "SMT-G7400";
	struct target_overrides o = { 0 };

	if (!arg || (strcmp(arg, "horizon") && strcmp(arg, "none"))) {
		reply("# error target preset horizon | none");
		return;
	}
	if (!strcmp(arg, "horizon")) {
		/* Pairs without security; secured pairing stops after key seed 0. */
		o.has_user = true;
		memcpy(o.user, horizon_user, sizeof(o.user));
		o.has_caps = true;
		o.caps = 0x03;
	}
	target_set_overrides(&o);
	reply("# ok target preset %s", arg);
	target_report();
}

/* target power <dBm> | default: transmit power for pair response and seeds */
static void handle_power(const char *arg)
{
	struct target_timing tm;
	char *end;
	long dbm = 0;

	if (arg && strcmp(arg, "default"))
		dbm = strtol(arg, &end, 10);
	if (!arg || (strcmp(arg, "default") && (*end || dbm < -40 || dbm > 8))) {
		reply("# error target power <-40..8 dBm> | default");
		return;
	}
	target_get_timing(&tm);
	tm.power = strcmp(arg, "default") ? (int8_t)dbm : TARGET_POWER_DEFAULT;
	target_set_timing(&tm);
	reply("# ok target power %s", arg);
	target_report();
}

/* "hid on|off": forward keys of paired remotes as USB keyboard. */
static void handle_hid(const char *arg)
{
	if (arg && (!strcmp(arg, "on") || !strcmp(arg, "off"))) {
		hid_set_enabled(!strcmp(arg, "on"));
	} else if (arg) {
		reply("# error hid: on or off");
		return;
	}
	reply("# hid enabled=%u", hid_is_enabled());
}

static void handle_target(const char *sub, char *rest)
{
	char *arg = next_word(&rest);
	unsigned long value;
	struct radio_status st;
	int err;

	if (!sub || !strcmp(sub, "status")) {
		target_report();
	} else if (!strcmp(sub, "on")) {
		radio_get_status(&st);
		value = st.dwell_ms ? DEFAULT_TARGET_CHANNEL : st.channel;
		if (arg && !parse_uint(arg, &value)) {
			reply("# error target on needs a channel");
			return;
		}
		err = target_on((uint8_t)MIN(value, 255));
		if (err) {
			reply("# error target on: %d", err);
			return;
		}
		reply("# ok target on %lu", value);
		target_report();
	} else if (!strcmp(sub, "off")) {
		target_off();
		reply("# ok target off");
	} else if (!strcmp(sub, "pair")) {
		value = DEFAULT_PAIR_SECONDS;
		if (arg && !parse_uint(arg, &value)) {
			reply("# error target pair needs seconds");
			return;
		}
		if (!target_is_on()) {
			reply("# error target is off");
			return;
		}
		target_open_pairing((uint32_t)value);
		reply("# ok target pair %lu", value);
	} else if (!strcmp(sub, "sweep")) {
		if (arg && !strcmp(arg, "off")) {
			target_sweep_stop();
			reply("# ok target sweep off");
			return;
		}
		value = 0;
		if (arg && !parse_uint(arg, &value)) {
			reply("# error target sweep [start] | off");
			return;
		}
		err = target_sweep((uint8_t)MIN(value, 255));
		if (err) {
			reply("# error target sweep: %d", err);
			return;
		}
		reply("# ok target sweep %lu", value);
	} else if (!strcmp(sub, "forget")) {
		target_forget();
		reply("# ok target forget");
	} else if (!strcmp(sub, "timing")) {
		handle_timing(arg, rest);
	} else if (!strcmp(sub, "addr")) {
		handle_addr(arg, rest);
	} else if (!strcmp(sub, "seeds")) {
		handle_seeds(arg, rest);
	} else if (!strcmp(sub, "seedack") || !strcmp(sub, "seedhop")) {
		handle_seed_flag(sub, arg);
	} else if (!strcmp(sub, "power")) {
		handle_power(arg);
	} else if (!strcmp(sub, "preset")) {
		handle_preset(arg);
	} else if (handle_override(sub, arg, rest)) {
		return;
	} else {
		reply("# error unknown target command %s", sub);
	}
}

/*
 * Lines the firmware itself sends. Right after opening, before the host has
 * switched its tty to raw mode, the kernel's line discipline echoes them
 * back; they are not commands.
 */
static bool is_own_output(const char *line)
{
	while (*line == ' ' || *line == '\t')
		line++;
	return line[0] == '#' || !strncmp(line, "psdu:", 5);
}

static void handle_command(char *line)
{
	char *cmd;
	char *arg;
	unsigned long value;
	int err;

	if (is_own_output(line))
		return;
	cmd = next_word(&line);
	arg = next_word(&line);
	/* line now points behind the second word */

	if (!cmd)
		return;

	if (!strcmp(cmd, "channel")) {
		if (!parse_uint(arg, &value)) {
			reply("# error channel needs a number %d..%d", RADIO_CHANNEL_MIN, RADIO_CHANNEL_MAX);
			return;
		}
		err = radio_set_channel((uint8_t)MIN(value, 255));
		if (err) {
			reply("# error channel %lu: %d", value, err);
			return;
		}
		reply("# ok channel %lu", value);
	} else if (!strcmp(cmd, "scan")) {
		value = DEFAULT_DWELL_MS;
		if (arg && !parse_uint(arg, &value)) {
			reply("# error scan needs a dwell time in ms");
			return;
		}
		err = radio_scan((uint32_t)value);
		if (err) {
			reply("# error scan %lu: %d", value, err);
			return;
		}
		reply("# ok scan %lu", value);
	} else if (!strcmp(cmd, "target")) {
		handle_target(arg, line);
	} else if (!strcmp(cmd, "start")) {
		err = radio_start();
		reply(err ? "# error start: %d" : "# ok start", err);
	} else if (!strcmp(cmd, "stop")) {
		err = radio_stop();
		reply(err ? "# error stop: %d" : "# ok stop", err);
	} else if (!strcmp(cmd, "hid")) {
		handle_hid(arg);
	} else if (!strcmp(cmd, "status")) {
		report_status();
	} else if (!strcmp(cmd, "version")) {
		reply("# version rf4ce-scanner " VERSION);
	} else if (!strcmp(cmd, "bootloader")) {
		reply("# ok bootloader");
		enter_bootloader();
	} else if (!strcmp(cmd, "help")) {
		reply("# commands: channel <11-26>, scan [dwell_ms], start, stop, status, version, bootloader, "
			"hid [on|off], target on [channel] | off | pair [seconds] | sweep [start] | sweep off | forget | status | "
			"vendor <id> [string] | user <text> | userhex <hex> | caps <hex> | devtype <hex> | "
			"profiles <hex> (each also: auto) | timing <rsp> <first> <gap> [tries] [retry] | "
			"addr <own> [alloc|auto] | seeds <seed0> [<rest>] | seedack|seedhop on|off | power <dBm>|default | preset horizon|none");
	} else {
		reply("# error unknown command %s", cmd);
	}
}

int main(void)
{
	char line[LINE_MAX];
	struct rx_frame frame;
	bool was_open = false;
	int err;

	led_init();
	target_init();
	err = hid_init();
	if (err)
		return err;
	err = usb_serial_init();
	if (err)
		return err;
	err = radio_init();
	if (err)
		return err;
	radio_scan(DEFAULT_DWELL_MS);
	/* Restores box mode and the pairing table if they were saved. */
	store_init();

	for (;;) {
		bool open = usb_serial_open();

		target_poll();
		store_poll();
		hid_poll();
		if (usb_serial_touch_1200())
			enter_bootloader();

		if (open && !was_open) {
			reply("# version rf4ce-scanner " VERSION);
			report_status();
		}
		was_open = open;

		while (usb_serial_read_line(line, sizeof(line)) >= 0)
			handle_command(line);

		/*
		 * Wait up to POLL_MS for the first frame, then take what is queued,
		 * bounded so commands are still read under load. Frames that arrive
		 * while nobody listens are discarded.
		 */
		k_timeout_t wait = K_MSEC(POLL_MS);

		for (int i = 0; i < FRAMES_PER_LOOP && radio_get_frame(&frame, wait) == 0; i++) {
			if (open)
				send_frame(&frame);
			target_handle(&frame);
			wait = K_NO_WAIT;
		}
	}
	return 0;
}
