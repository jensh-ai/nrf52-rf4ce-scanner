/* ECB peripheral emulated with OpenSSL: the data pointer holds key, clear and cipher text. */
#include <stdint.h>
#include <stdbool.h>
#include <openssl/evp.h>
#define NRF_ECB 0
enum { NRF_ECB_TASK_STARTECB, NRF_ECB_EVENT_ENDECB, NRF_ECB_EVENT_ERRORECB };
static const uint8_t *ecb_ptr;
static inline void nrf_ecb_event_clear(int r, int e) { (void)r; (void)e; }
static inline void nrf_ecb_data_pointer_set(int r, const void *p) { (void)r; ecb_ptr = p; }
static inline void nrf_ecb_task_trigger(int r, int t)
{
	EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
	int n;
	(void)r; (void)t;
	EVP_EncryptInit_ex(c, EVP_aes_128_ecb(), NULL, ecb_ptr, NULL);
	EVP_CIPHER_CTX_set_padding(c, 0);
	EVP_EncryptUpdate(c, (uint8_t *)ecb_ptr + 32, &n, ecb_ptr + 16, 16);
	EVP_CIPHER_CTX_free(c);
}
static inline bool nrf_ecb_event_check(int r, int e) { (void)r; return e == NRF_ECB_EVENT_ENDECB; }
