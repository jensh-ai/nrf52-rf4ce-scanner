/*
 * RF4CE target ("box") mode: answers discovery and pair requests of a
 * controller (remote), sends the key seeds, verifies the link key with the
 * controller's ping and decrypts its frames. Described in
 * docs/protocols/rf4ce.md, commands in docs/protocol.md.
 */

#ifndef TARGET_H
#define TARGET_H

#include <stdbool.h>
#include <stdint.h>

#include "radio.h"

#define TARGET_USER_LEN	15
#define TARGET_MAX_PAIRS	4

/*
 * Values the discovery and pair responses announce instead of mirroring
 * the controller's request. Fields without has_* flag (num_prof 0) mirror.
 */
struct target_overrides {
	bool has_vendor;
	uint16_t vendor_id;
	uint8_t vendor_str[7];
	bool has_user;
	uint8_t user[TARGET_USER_LEN];
	bool has_caps;
	uint8_t caps;
	bool has_dev_type;
	uint8_t dev_type;
	uint8_t num_prof;
	uint8_t profiles[7];
};

/*
 * Pairing parameters, changeable at run time to probe what the controller
 * expects. Pauses in ms; alloc_addr 0 = automatic (0x0001 + table slot).
 */
struct target_timing {
	uint16_t rsp_ms;	/* before the pair response */
	uint16_t first_ms;	/* between pair response and first key seed */
	uint16_t gap_ms;	/* between key seeds */
	uint8_t tries;		/* per pair response and key seed */
	uint16_t retry_ms;	/* between tries */
	uint16_t alloc_addr;	/* network address given to the controller */
	uint8_t seed_addr0;	/* TARGET_SEEDS_*: how key seed 0 is addressed */
	uint8_t seed_addr;	/* TARGET_SEEDS_*: how the other key seeds are */
	bool seed_noack;	/* send key seeds without acknowledgement request */
	bool seed_hop;		/* retry an unacknowledged seed on channels 15/20/25 */
	int8_t power;		/* dBm for pair response and seeds, TARGET_POWER_DEFAULT: unchanged */
};

#define TARGET_POWER_DEFAULT	127
#define TARGET_POWER_NORMAL	0	/* the driver's default, restored afterwards */

/* Key seed addressing: destination mode and destination PAN. */
#define TARGET_SEEDS_LONG	0	/* long, controller's PAN (from the pair request) */
#define TARGET_SEEDS_LONG_OWN	1	/* long, own PAN */
#define TARGET_SEEDS_SHORT	2	/* allocated short address, own PAN */
#define TARGET_SEEDS_NUM	3

extern const char *const target_seed_names[TARGET_SEEDS_NUM];

/*
 * What survives a reset (store.c keeps it in flash): box mode, channel,
 * response overrides and the pairing table. Frame counters of received
 * frames are not kept; the own transmit counter jumps ahead on restore.
 */
struct target_saved_pair {
	uint8_t ieee[8];
	uint16_t pan;
	uint16_t short_addr;
	uint8_t secured;
	uint8_t verified;
	uint8_t key[16];
};

struct target_saved {
	uint8_t version;	/* TARGET_SAVED_VERSION */
	uint8_t on;
	uint8_t channel;
	uint8_t num_pairs;
	uint32_t tx_counter;
	struct target_overrides ovr;
	struct target_saved_pair pairs[TARGET_MAX_PAIRS];
};

#define TARGET_SAVED_VERSION	1

void target_init(void);
void target_export(struct target_saved *s);
/* Restores the state; switches box mode on if it was on. */
int target_import(const struct target_saved *s);
/* Implemented by store.c: the saved state changed, write it soon. */
void target_state_changed(void);
int target_on(uint8_t channel);
void target_off(void);
bool target_is_on(void);
/* Accept discovery and pair requests for the given time. */
void target_open_pairing(uint32_t seconds);
void target_forget(void);
void target_set_overrides(const struct target_overrides *o);
void target_get_overrides(struct target_overrides *o);
void target_set_timing(const struct target_timing *tm);
void target_get_timing(struct target_timing *tm);
/* Own network (short) address; applied to the radio filter at once if on. */
int target_set_short(uint16_t short_addr);
void target_report(void);
/*
 * Try the built-in response variants one discovery round each, starting at
 * start; pairing stays open. A round ends after ROUND_GAP_MS without
 * discovery requests. Stops at the first pair request.
 */
int target_sweep(uint8_t start);
void target_sweep_stop(void);
/* Call regularly (main loop): detects the end of discovery rounds. */
void target_poll(void);
/* Called for every received frame. May transmit (blocks while it does). */
void target_handle(const struct rx_frame *frame);

#endif /* TARGET_H */
