/*
 * Box mode state in flash. target.c reports changes through
 * target_state_changed(); the state is written SAVE_DELAY_MS later, and only
 * if it differs from what is already stored, to spare the flash.
 */

#include <errno.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>

#include "store.h"
#include "target.h"
#include "usb_serial.h"

#define SAVE_DELAY_MS	1000
#define KEY		"rf4ce/target"

static struct target_saved saved;	/* what the flash holds */
static int64_t save_at;			/* uptime in ms, 0: nothing pending */

void target_state_changed(void)
{
	save_at = k_uptime_get() + SAVE_DELAY_MS;
}

static int load_cb(const char *key, size_t len, settings_read_cb read_cb, void *cb_arg, void *param)
{
	ARG_UNUSED(param);
	if (key && strcmp(key, "target"))
		return 0;
	if (len != sizeof(saved))
		return 0;	/* other layout: ignore, overwritten on the next save */
	if (read_cb(cb_arg, &saved, sizeof(saved)) != sizeof(saved))
		memset(&saved, 0, sizeof(saved));
	return 0;
}

int store_init(void)
{
	int err = settings_subsys_init();

	if (err)
		return err;
	err = settings_load_subtree_direct("rf4ce", load_cb, NULL);
	if (err || saved.version != TARGET_SAVED_VERSION)
		return err;
	err = target_import(&saved);
	/* Importing switches box mode on, which counts as a change: skip it. */
	save_at = 0;
	return err;
}

void store_poll(void)
{
	struct target_saved now;
	int err;

	if (!save_at || k_uptime_get() < save_at)
		return;
	save_at = 0;
	target_export(&now);
	if (!memcmp(&now, &saved, sizeof(now)))
		return;
	/* Only the transmit counter moved: not worth a flash write. */
	now.tx_counter = saved.tx_counter;
	if (saved.version && !memcmp(&now, &saved, sizeof(now)))
		return;
	target_export(&now);
	err = settings_save_one(KEY, &now, sizeof(now));
	if (err) {
		usb_serial_printf("# error target save: %d", err);
		return;
	}
	saved = now;
	usb_serial_printf("# target saved pairs=%u on=%u", now.num_pairs, now.on);
}
