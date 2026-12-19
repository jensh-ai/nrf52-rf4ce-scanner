/*
 * Host link: the USB CDC ACM serial port (interrupt driven, with ring
 * buffers in both directions) and the WebUSB vendor interface
 * (vendor_link.c). Input from either is split into lines for the command
 * parser; output goes to every open link.
 */

#include <errno.h>
#include <stdarg.h>
#include <string.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/drivers/uart/cdc_acm.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/ring_buffer.h>
#include <zephyr/usb/usb_device.h>

#include "usb_serial.h"
#include "vendor_link.h"

#define TX_BUF_SIZE	8192
#define RX_BUF_SIZE	256
#define TOUCH_BAUD	1200

static const struct device *const cdc = DEVICE_DT_GET_ONE(zephyr_cdc_acm_uart);

RING_BUF_DECLARE(tx_buf, TX_BUF_SIZE);
RING_BUF_DECLARE(rx_buf, RX_BUF_SIZE);
static struct k_spinlock tx_lock;
static atomic_t touched;

static void cdc_rx(const struct device *dev)
{
	uint8_t chunk[64];
	int n;

	while ((n = uart_fifo_read(dev, chunk, sizeof(chunk))) > 0) {
		/* Input beyond the buffer is dropped; commands are short. */
		ring_buf_put(&rx_buf, chunk, (uint32_t)n);
	}
}

static void cdc_tx(const struct device *dev)
{
	k_spinlock_key_t key = k_spin_lock(&tx_lock);
	uint8_t *data;
	uint32_t len = ring_buf_get_claim(&tx_buf, &data, 64);
	int sent = len ? uart_fifo_fill(dev, data, (int)len) : 0;

	ring_buf_get_finish(&tx_buf, sent > 0 ? (uint32_t)sent : 0);
	if (ring_buf_is_empty(&tx_buf))
		uart_irq_tx_disable(dev);
	k_spin_unlock(&tx_lock, key);
}

static void cdc_isr(const struct device *dev, void *user_data)
{
	ARG_UNUSED(user_data);

	while (uart_irq_update(dev) && uart_irq_is_pending(dev)) {
		if (uart_irq_rx_ready(dev))
			cdc_rx(dev);
		if (uart_irq_tx_ready(dev))
			cdc_tx(dev);
	}
}

static void dte_rate_cb(const struct device *dev, uint32_t rate)
{
	ARG_UNUSED(dev);
	if (rate == TOUCH_BAUD)
		atomic_set(&touched, 1);
}

static bool cdc_open(void)
{
	uint32_t dtr = 0;

	return uart_line_ctrl_get(cdc, UART_LINE_CTRL_DTR, &dtr) == 0 && dtr;
}

/* Open on either link: the CDC port (DTR) or the WebUSB vendor interface. */
bool usb_serial_open(void)
{
	return cdc_open() || vendor_link_open();
}

size_t usb_serial_space(void)
{
	return ring_buf_space_get(&tx_buf);
}

static bool cdc_write(const char *text, size_t len)
{
	k_spinlock_key_t key = k_spin_lock(&tx_lock);
	bool fits = ring_buf_space_get(&tx_buf) >= len;

	if (fits)
		ring_buf_put(&tx_buf, (const uint8_t *)text, (uint32_t)len);
	k_spin_unlock(&tx_lock, key);
	if (fits)
		uart_irq_tx_enable(cdc);
	return fits;
}

/*
 * Output goes to every open link. With none open it is still queued on the
 * CDC port, as before the vendor link existed.
 */
bool usb_serial_write(const char *text, size_t len)
{
	bool vendor = vendor_link_open();
	bool ok = true;

	if (cdc_open() || !vendor)
		ok = cdc_write(text, len);
	if (vendor)
		ok = vendor_link_write(text, len) && ok;
	return ok;
}

void usb_serial_printf(const char *fmt, ...)
{
	/* Long enough for "# tx" with a full 127-byte PSDU in hex and for help. */
	char line[512];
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

static int cdc_read_line(char *buf, size_t size)
{
	uint8_t peek[RX_BUF_SIZE];
	uint32_t avail;
	uint32_t i;

	/* Look for a line end without consuming anything yet. */
	uart_irq_rx_disable(cdc);
	avail = ring_buf_peek(&rx_buf, peek, sizeof(peek));
	for (i = 0; i < avail; i++) {
		if (peek[i] == '\n' || peek[i] == '\r')
			break;
	}
	if (i == avail) {
		/* A full buffer without a line end is garbage: drop it. */
		if (avail == RX_BUF_SIZE)
			ring_buf_reset(&rx_buf);
		uart_irq_rx_enable(cdc);
		return -EAGAIN;
	}
	ring_buf_get(&rx_buf, NULL, i + 1);
	uart_irq_rx_enable(cdc);

	i = MIN(i, size - 1);
	memcpy(buf, peek, i);
	buf[i] = '\0';
	return (int)i;
}

int usb_serial_read_line(char *buf, size_t size)
{
	int n = cdc_read_line(buf, size);

	return n >= 0 ? n : vendor_link_read_line(buf, size);
}

bool usb_serial_touch_1200(void)
{
	return atomic_get(&touched) != 0;
}

int usb_serial_init(void)
{
	int err;

	if (!device_is_ready(cdc))
		return -ENODEV;

	uart_irq_callback_user_data_set(cdc, cdc_isr, NULL);
	cdc_acm_dte_rate_callback_set(cdc, dte_rate_cb);

	err = usb_enable(NULL);
	if (err)
		return err;
	uart_irq_rx_enable(cdc);
	return 0;
}
