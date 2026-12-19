/*
 * AES-128 CCM* with the nRF52840 ECB peripheral (13-byte nonce, L = 2), as
 * used by RF4CE network security.
 */

#ifndef CCM_H
#define CCM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CCM_KEY_LEN	16
#define CCM_NONCE_LEN	13

/* Encrypt data in place and append the MIC (mic_len bytes) behind it. */
void ccm_encrypt(const uint8_t key[CCM_KEY_LEN], const uint8_t nonce[CCM_NONCE_LEN],
	const uint8_t *aad, size_t aad_len, uint8_t *data, size_t len, size_t mic_len);

/*
 * Decrypt in place; data holds len bytes of ciphertext followed by the MIC.
 * Returns false (data undefined) if the MIC does not match.
 */
bool ccm_decrypt(const uint8_t key[CCM_KEY_LEN], const uint8_t nonce[CCM_NONCE_LEN],
	const uint8_t *aad, size_t aad_len, uint8_t *data, size_t len, size_t mic_len);

#endif /* CCM_H */
