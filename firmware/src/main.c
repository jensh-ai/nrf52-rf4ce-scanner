/*
 * RF4CE / IEEE 802.15.4 scanner for the nice!nano (nRF52840).
 *
 * Every received frame goes to the host as one text line over USB CDC ACM,
 * commands come back the same way. The protocol is described in
 * docs/protocol.md.
 */

#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/reboot.h>
#include <hal/nrf_power.h>

#include "led.h"
#include "radio.h"
#include "usb_serial.h"

#define VERSION		"1.0.1"
#define DEFAULT_DWELL_MS	300
#define POLL_MS		10
#define FRAMES_PER_LOOP	16
#define LINE_MAX	64
/* "psdu: " + 2 * 127 hex digits + metadata */
#define FRAME_LINE_MAX	(6 + 2 * RADIO_PSDU_MAX + 80)

#define UF2_MAGIC	0x57	/* Adafruit nRF52 bootloader: start in UF2 mode */
#define DBL_RESET_MEM	((volatile uint32_t *)0x20007F7CUL)
#define DBL_RESET_MAGIC	0x5A1AD5UL

static uint32_t overflow;	/* frames lost because the host did not read */

static void reply(const char *fmt, ...)
{
	char line[128];
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintk(line, sizeof(line) - 1, fmt, ap);
	va_end(ap);
	if (n < 0)
		return;
	n = MIN(n, (int)sizeof(line) - 2);
	line[n++] = '\n';
	usb_serial_write(line, (size_t)n);
}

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

static void handle_command(char *line)
{
	char *cmd = next_word(&line);
	char *arg = next_word(&line);
	unsigned long value;
	int err;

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
	} else if (!strcmp(cmd, "start")) {
		err = radio_start();
		reply(err ? "# error start: %d" : "# ok start", err);
	} else if (!strcmp(cmd, "stop")) {
		err = radio_stop();
		reply(err ? "# error stop: %d" : "# ok stop", err);
	} else if (!strcmp(cmd, "status")) {
		report_status();
	} else if (!strcmp(cmd, "version")) {
		reply("# version rf4ce-scanner " VERSION);
	} else if (!strcmp(cmd, "bootloader")) {
		reply("# ok bootloader");
		enter_bootloader();
	} else if (!strcmp(cmd, "help")) {
		reply("# commands: channel <11-26>, scan [dwell_ms], start, stop, status, version, bootloader");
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
	err = usb_serial_init();
	if (err)
		return err;
	err = radio_init();
	if (err)
		return err;
	radio_scan(DEFAULT_DWELL_MS);

	for (;;) {
		bool open = usb_serial_open();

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
			wait = K_NO_WAIT;
		}
	}
	return 0;
}
