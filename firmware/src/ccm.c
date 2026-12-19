/*
 * AES-128 CCM* on top of the ECB peripheral (single block AES encryption).
 * Only called from the main thread; the radio driver does not use the ECB
 * without CONFIG_NRF_802154_ENCRYPTION.
 */

#include <string.h>
#include <zephyr/kernel.h>
#include <hal/nrf_ecb.h>

#include "ccm.h"

#define BLOCK	16
#define L	2

static struct {
	uint8_t key[BLOCK];
	uint8_t in[BLOCK];
	uint8_t out[BLOCK];
} ecb;

static void aes_block(const uint8_t key[BLOCK], const uint8_t in[BLOCK], uint8_t out[BLOCK])
{
	memcpy(ecb.key, key, BLOCK);
	memcpy(ecb.in, in, BLOCK);
	nrf_ecb_event_clear(NRF_ECB, NRF_ECB_EVENT_ENDECB);
	nrf_ecb_event_clear(NRF_ECB, NRF_ECB_EVENT_ERRORECB);
	nrf_ecb_data_pointer_set(NRF_ECB, &ecb);
	nrf_ecb_task_trigger(NRF_ECB, NRF_ECB_TASK_STARTECB);
	while (!nrf_ecb_event_check(NRF_ECB, NRF_ECB_EVENT_ENDECB) &&
	       !nrf_ecb_event_check(NRF_ECB, NRF_ECB_EVENT_ERRORECB)) {
	}
	memcpy(out, ecb.out, BLOCK);
}

static void counter_block(const uint8_t nonce[CCM_NONCE_LEN], uint16_t index, uint8_t block[BLOCK])
{
	block[0] = L - 1;
	memcpy(block + 1, nonce, CCM_NONCE_LEN);
	block[14] = index >> 8;
	block[15] = index & 0xff;
}

/* XOR data with the key stream starting at counter 1. */
static void ctr(const uint8_t key[BLOCK], const uint8_t nonce[CCM_NONCE_LEN], uint8_t *data, size_t len)
{
	uint8_t a[BLOCK];
	uint8_t s[BLOCK];

	for (size_t off = 0, i = 1; off < len; off += BLOCK, i++) {
		counter_block(nonce, (uint16_t)i, a);
		aes_block(key, a, s);
		for (size_t j = 0; j < BLOCK && off + j < len; j++)
			data[off + j] ^= s[j];
	}
}

/* Feed bytes into the CBC-MAC state, zero padding the last block. */
static void cbc_feed(const uint8_t key[BLOCK], uint8_t x[BLOCK], const uint8_t *data, size_t len)
{
	for (size_t off = 0; off < len; off += BLOCK) {
		for (size_t j = 0; j < BLOCK && off + j < len; j++)
			x[j] ^= data[off + j];
		aes_block(key, x, x);
	}
}

static void tag(const uint8_t key[BLOCK], const uint8_t nonce[CCM_NONCE_LEN],
	const uint8_t *aad, size_t aad_len, const uint8_t *plain, size_t len,
	size_t mic_len, uint8_t out[BLOCK])
{
	uint8_t x[BLOCK];
	uint8_t a[BLOCK];
	uint8_t s0[BLOCK];
	uint8_t hdr[BLOCK + 2];
	size_t first;

	x[0] = (aad_len ? 0x40 : 0) | (((mic_len - 2) / 2) << 3) | (L - 1);
	memcpy(x + 1, nonce, CCM_NONCE_LEN);
	x[14] = len >> 8;
	x[15] = len & 0xff;
	aes_block(key, x, x);

	if (aad_len) {
		/* Length prefix and as much AAD as fits the first block. */
		hdr[0] = aad_len >> 8;
		hdr[1] = aad_len & 0xff;
		first = MIN(aad_len, BLOCK - 2);
		memcpy(hdr + 2, aad, first);
		cbc_feed(key, x, hdr, first + 2);
		if (aad_len > first)
			cbc_feed(key, x, aad + first, aad_len - first);
	}
	cbc_feed(key, x, plain, len);

	counter_block(nonce, 0, a);
	aes_block(key, a, s0);
	for (size_t j = 0; j < BLOCK; j++)
		out[j] = x[j] ^ s0[j];
}

void ccm_encrypt(const uint8_t key[CCM_KEY_LEN], const uint8_t nonce[CCM_NONCE_LEN],
	const uint8_t *aad, size_t aad_len, uint8_t *data, size_t len, size_t mic_len)
{
	uint8_t t[BLOCK];

	tag(key, nonce, aad, aad_len, data, len, mic_len, t);
	ctr(key, nonce, data, len);
	memcpy(data + len, t, mic_len);
}

bool ccm_decrypt(const uint8_t key[CCM_KEY_LEN], const uint8_t nonce[CCM_NONCE_LEN],
	const uint8_t *aad, size_t aad_len, uint8_t *data, size_t len, size_t mic_len)
{
	uint8_t t[BLOCK];
	uint8_t diff = 0;

	ctr(key, nonce, data, len);
	tag(key, nonce, aad, aad_len, data, len, mic_len, t);
	for (size_t j = 0; j < mic_len; j++)
		diff |= t[j] ^ data[len + j];
	return diff == 0;
}
