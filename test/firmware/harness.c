/*
 * Host harness for the target firmware code. Reads commands from stdin:
 *   rx <hex psdu>    deliver a received frame
 *   on <channel>     target on
 *   pair <seconds>   open pairing
 *   status           target report
 *   ovr              fixed response overrides (Samsung, user string, caps 0x0f)
 *   time <ms>        set the uptime, then run target_poll()
 *   sweep <start>    target_sweep()
 * HID reports from keys.c are printed as "hid <hex>".
 * Everything the firmware prints (and every transmitted frame as "# tx")
 * goes to stdout.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "target.h"
#include "usb_serial.h"

static uint32_t rand_state = 12345;
static int64_t uptime = 1000;

int64_t k_uptime_get(void) { return uptime; }

void sys_rand_get(void *dst, size_t len)
{
	uint8_t *p = dst;
	for (size_t i = 0; i < len; i++) {
		rand_state = rand_state * 1103515245 + 12345;
		p[i] = rand_state >> 16;
	}
}

void usb_serial_printf(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	printf("\n");
}

int radio_set_channel(uint8_t channel) { (void)channel; return 0; }
int radio_set_identity(uint16_t pan, uint16_t s, const uint8_t ieee[8], bool ack) { (void)pan; (void)s; (void)ieee; (void)ack; return 0; }
int radio_tx(const uint8_t *psdu, size_t len) { (void)psdu; (void)len; return 0; }
int radio_set_tx_power(int16_t dbm) { (void)dbm; return 0; }

/* hid.c is not part of the harness: reports are printed. */
void hid_send(const uint8_t *report, size_t len)
{
	printf("hid ");
	for (size_t i = 0; i < len; i++)
		printf("%02x", report[i]);
	printf("\n");
}

/* store.c is not part of the harness: "save" prints the exported state. */
static struct target_saved saved;
void target_state_changed(void) { }

int main(void)
{
	char line[1024];

	target_init();
	while (fgets(line, sizeof(line), stdin)) {
		line[strcspn(line, "\r\n")] = 0;
		if (!strncmp(line, "rx ", 3)) {
			struct rx_frame f = { .lqi = 200, .channel = 15 };
			const char *h = line + 3;
			f.len = strlen(h) / 2;
			for (int i = 0; i < f.len; i++)
				sscanf(h + 2 * i, "%2hhx", &f.psdu[i]);
			target_handle(&f);
		} else if (!strncmp(line, "on ", 3)) {
			target_on(atoi(line + 3));
		} else if (!strncmp(line, "pair ", 5)) {
			target_open_pairing(atoi(line + 5));
		} else if (!strcmp(line, "ovr")) {
			struct target_overrides o = {
				.has_vendor = true, .vendor_id = 0x0003, .vendor_str = "SAMSUNG",
				.has_user = true, .user = "SMT-G7400",
				.has_caps = true, .caps = 0x0f,
			};
			target_set_overrides(&o);
		} else if (!strcmp(line, "horizon")) {
			struct target_overrides o = {
				.has_user = true, .user = "SMT-G7400",
				.has_caps = true, .caps = 0x03,
			};
			target_set_overrides(&o);
		} else if (!strncmp(line, "time ", 5)) {
			uptime = atoll(line + 5);
			target_poll();
		} else if (!strncmp(line, "sweep ", 6)) {
			if (target_sweep(atoi(line + 6)))
				printf("sweep failed\n");
		} else if (!strcmp(line, "save")) {
			target_export(&saved);
			printf("saved pairs=%u on=%u channel=%u\n", saved.num_pairs, saved.on, saved.channel);
		} else if (!strcmp(line, "restore")) {
			target_off();
			target_forget();
			printf("restore %d\n", target_import(&saved));
		} else if (!strcmp(line, "status")) {
			target_report();
		}
		fflush(stdout);
	}
	return 0;
}
