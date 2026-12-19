/*
 * IEEE 802.15.4 raw mode receiver.
 *
 * With CONFIG_IEEE802154_RAW_MODE the radio driver has no network interface
 * and passes every received frame to net_recv_data(), which the application
 * provides. The driver already checks the FCS and strips it.
 */

#include <errno.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/net/ieee802154_pkt.h>
#include <zephyr/net/ieee802154_radio.h>
#include <zephyr/net/net_pkt.h>
#include <nrf_802154.h>

#include "led.h"
#include "radio.h"

#define RX_QUEUE_LEN	16

/* RF4CE uses channels 15, 20 and 25, so a scan visits them first. */
static const uint8_t scan_order[] = {
	15, 20, 25, 11, 12, 13, 14, 16, 17, 18, 19, 21, 22, 23, 24, 26,
};

static const struct device *const dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_ieee802154));
static const struct ieee802154_radio_api *api;

K_MSGQ_DEFINE(rx_queue, sizeof(struct rx_frame), RX_QUEUE_LEN, 4);
static K_MUTEX_DEFINE(lock);

static atomic_t received;
static atomic_t dropped;
static atomic_t cur_channel;
static uint32_t dwell_ms;
static size_t scan_pos;
static bool running;

static void hop(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(hop_work, hop);

/* ---- driver callbacks --------------------------------------------------- */

int net_recv_data(struct net_if *iface, struct net_pkt *pkt)
{
	struct rx_frame frame;
	size_t len = net_pkt_get_len(pkt);

	ARG_UNUSED(iface);

	frame.time_us = k_ticks_to_us_floor64(k_uptime_ticks());
	frame.rssi = net_pkt_ieee802154_rssi_dbm(pkt);
	frame.lqi = net_pkt_ieee802154_lqi(pkt);
	frame.channel = (uint8_t)atomic_get(&cur_channel);
	frame.len = (uint8_t)MIN(len, sizeof(frame.psdu));

	net_pkt_cursor_init(pkt);
	if (net_pkt_read(pkt, frame.psdu, frame.len) < 0)
		goto out;

	atomic_inc(&received);
	if (k_msgq_put(&rx_queue, &frame, K_NO_WAIT) < 0)
		atomic_inc(&dropped);
	led_flash();
out:
	/* Returning 0 means the packet is ours to release. */
	net_pkt_unref(pkt);
	return 0;
}

enum net_verdict ieee802154_handle_ack(struct net_if *iface, struct net_pkt *pkt)
{
	ARG_UNUSED(iface);
	ARG_UNUSED(pkt);
	return NET_CONTINUE;
}

/* ---- channel control ---------------------------------------------------- */

static int tune(uint8_t channel)
{
	int err = api->set_channel(dev, channel);

	if (err)
		return err;
	atomic_set(&cur_channel, channel);
	return 0;
}

static void hop(struct k_work *work)
{
	ARG_UNUSED(work);

	k_mutex_lock(&lock, K_FOREVER);
	if (dwell_ms) {
		scan_pos = (scan_pos + 1) % ARRAY_SIZE(scan_order);
		tune(scan_order[scan_pos]);
		k_work_schedule(&hop_work, K_MSEC(dwell_ms));
	}
	k_mutex_unlock(&lock);
}

int radio_set_channel(uint8_t channel)
{
	int err;

	if (channel < RADIO_CHANNEL_MIN || channel > RADIO_CHANNEL_MAX)
		return -EINVAL;

	k_mutex_lock(&lock, K_FOREVER);
	dwell_ms = 0;
	k_work_cancel_delayable(&hop_work);
	err = tune(channel);
	k_mutex_unlock(&lock);
	return err;
}

int radio_set_tx_power(int16_t dbm)
{
	int err;

	k_mutex_lock(&lock, K_FOREVER);
	err = api->set_txpower(dev, dbm);
	k_mutex_unlock(&lock);
	return err;
}

int radio_scan(uint32_t dwell)
{
	int err;

	if (dwell < 10 || dwell > 60000)
		return -EINVAL;

	k_mutex_lock(&lock, K_FOREVER);
	dwell_ms = dwell;
	scan_pos = 0;
	err = tune(scan_order[0]);
	if (!err)
		k_work_reschedule(&hop_work, K_MSEC(dwell_ms));
	k_mutex_unlock(&lock);
	return err;
}

int radio_start(void)
{
	int err;

	k_mutex_lock(&lock, K_FOREVER);
	err = api->start(dev);
	if (!err)
		running = true;
	k_mutex_unlock(&lock);
	return err;
}

int radio_stop(void)
{
	int err;

	k_mutex_lock(&lock, K_FOREVER);
	err = api->stop(dev);
	if (!err)
		running = false;
	k_mutex_unlock(&lock);
	return err;
}

void radio_get_status(struct radio_status *status)
{
	k_mutex_lock(&lock, K_FOREVER);
	status->received = (uint32_t)atomic_get(&received);
	status->dropped = (uint32_t)atomic_get(&dropped);
	status->dwell_ms = dwell_ms;
	status->channel = (uint8_t)atomic_get(&cur_channel);
	status->running = running;
	k_mutex_unlock(&lock);
}

int radio_set_identity(uint16_t pan, uint16_t short_addr, const uint8_t ieee[8], bool ack)
{
	struct ieee802154_filter filter;
	int err;

	k_mutex_lock(&lock, K_FOREVER);
	filter.pan_id = pan;
	err = api->filter(dev, true, IEEE802154_FILTER_TYPE_PAN_ID, &filter);
	if (!err) {
		filter.short_addr = short_addr;
		err = api->filter(dev, true, IEEE802154_FILTER_TYPE_SHORT_ADDR, &filter);
	}
	if (!err) {
		filter.ieee_addr = (uint8_t *)ieee;
		err = api->filter(dev, true, IEEE802154_FILTER_TYPE_IEEE_ADDR, &filter);
	}
	nrf_802154_auto_ack_set(ack);
	k_mutex_unlock(&lock);
	return err;
}

int radio_tx(const uint8_t *psdu, size_t len)
{
	enum ieee802154_tx_mode mode = IEEE802154_TX_MODE_CCA;
	struct net_pkt *pkt;
	int err;

	if (len > RADIO_PSDU_MAX - 2)
		return -EMSGSIZE;
	pkt = net_pkt_alloc_with_buffer(NULL, len, AF_UNSPEC, 0, K_MSEC(100));
	if (!pkt)
		return -ENOMEM;
	err = net_pkt_write(pkt, psdu, len);
	if (err)
		goto out;
	if (api->get_capabilities(dev) & IEEE802154_HW_CSMA)
		mode = IEEE802154_TX_MODE_CSMA_CA;

	k_mutex_lock(&lock, K_FOREVER);
	err = api->tx(dev, mode, pkt, pkt->buffer);
	k_mutex_unlock(&lock);
out:
	net_pkt_unref(pkt);
	return err;
}

int radio_get_frame(struct rx_frame *frame, k_timeout_t timeout)
{
	return k_msgq_get(&rx_queue, frame, timeout);
}

int radio_init(void)
{
	struct ieee802154_config cfg = { .promiscuous = true };
	int err;

	if (!device_is_ready(dev))
		return -ENODEV;
	api = (const struct ieee802154_radio_api *)dev->api;

	err = api->configure(dev, IEEE802154_CONFIG_PROMISCUOUS, &cfg);
	if (err)
		return err;
	/* A sniffer must never answer: no automatic acknowledgements. */
	nrf_802154_auto_ack_set(false);

	err = tune(scan_order[0]);
	if (err)
		return err;
	return radio_start();
}
