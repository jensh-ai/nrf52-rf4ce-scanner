/*
 * IEEE 802.15.4 receiver in raw mode: promiscuous, no acknowledgements,
 * optional channel scan.
 */

#ifndef RADIO_H
#define RADIO_H

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/kernel.h>

#define RADIO_CHANNEL_MIN	11
#define RADIO_CHANNEL_MAX	26
#define RADIO_PSDU_MAX		127

struct rx_frame {
	uint64_t time_us;	/* uptime at reception */
	int16_t rssi;		/* dBm, INT16_MIN if unknown */
	uint8_t lqi;
	uint8_t channel;
	uint8_t len;		/* PSDU length without FCS */
	uint8_t psdu[RADIO_PSDU_MAX];
};

struct radio_status {
	uint32_t received;
	uint32_t dropped;	/* frames lost because the queue was full */
	uint32_t dwell_ms;	/* 0: fixed channel */
	uint8_t channel;
	bool running;
};

int radio_init(void);
int radio_start(void);
int radio_stop(void);
/* Fixed channel; ends a running scan. */
int radio_set_channel(uint8_t channel);
/* Hop over all channels (15, 20, 25 first), dwell_ms on each. */
int radio_scan(uint32_t dwell_ms);
void radio_get_status(struct radio_status *status);
/*
 * Own addresses for frame filtering and automatic acknowledgements. With
 * ack false the radio never answers (pure sniffer).
 */
int radio_set_identity(uint16_t pan, uint16_t short_addr, const uint8_t ieee[8], bool ack);
/*
 * Send a frame (PSDU without FCS) with CSMA-CA. If the frame requests an
 * acknowledgement, returns 0 only when one was received (-ENOMSG if not).
 */
int radio_tx(const uint8_t *psdu, size_t len);
/* Transmit power in dBm (the driver clamps it to what the chip supports). */
int radio_set_tx_power(int16_t dbm);
int radio_get_frame(struct rx_frame *frame, k_timeout_t timeout);

#endif /* RADIO_H */
