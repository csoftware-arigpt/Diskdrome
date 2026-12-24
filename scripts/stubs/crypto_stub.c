/* Link-time stub for libcrypto.so.1.1 (the device ships the real library in
 * /usr/lib).  Only used to satisfy the linker; never packaged.
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0
 */
#include <stddef.h>

typedef struct evp_cipher_ctx_st EVP_CIPHER_CTX;
typedef struct evp_cipher_st EVP_CIPHER;
typedef struct evp_md_st EVP_MD;

EVP_CIPHER_CTX *EVP_CIPHER_CTX_new(void) { return 0; }
void EVP_CIPHER_CTX_free(EVP_CIPHER_CTX *ctx) { (void)ctx; }
const EVP_CIPHER *EVP_aes_256_gcm(void) { return 0; }
int EVP_EncryptInit_ex(EVP_CIPHER_CTX *ctx, const EVP_CIPHER *type, void *impl,
                       const unsigned char *key, const unsigned char *iv) {
    (void)ctx; (void)type; (void)impl; (void)key; (void)iv; return 0;
}
int EVP_EncryptUpdate(EVP_CIPHER_CTX *ctx, unsigned char *out, int *outl,
                      const unsigned char *in, int inl) {
    (void)ctx; (void)out; (void)outl; (void)in; (void)inl; return 0;
}
int EVP_EncryptFinal_ex(EVP_CIPHER_CTX *ctx, unsigned char *out, int *outl) {
    (void)ctx; (void)out; (void)outl; return 0;
}
int EVP_DecryptInit_ex(EVP_CIPHER_CTX *ctx, const EVP_CIPHER *type, void *impl,
                       const unsigned char *key, const unsigned char *iv) {
    (void)ctx; (void)type; (void)impl; (void)key; (void)iv; return 0;
}
int EVP_DecryptUpdate(EVP_CIPHER_CTX *ctx, unsigned char *out, int *outl,
                      const unsigned char *in, int inl) {
    (void)ctx; (void)out; (void)outl; (void)in; (void)inl; return 0;
}
int EVP_DecryptFinal_ex(EVP_CIPHER_CTX *ctx, unsigned char *outm, int *outl) {
    (void)ctx; (void)outm; (void)outl; return 0;
}
int EVP_CIPHER_CTX_ctrl(EVP_CIPHER_CTX *ctx, int type, int arg, void *ptr) {
    (void)ctx; (void)type; (void)arg; (void)ptr; return 0;
}
const EVP_MD *EVP_sha256(void) { return 0; }
int PKCS5_PBKDF2_HMAC(const char *pass, int passlen, const unsigned char *salt, int saltlen,
                      int iter, const EVP_MD *digest, int keylen, unsigned char *out) {
    (void)pass; (void)passlen; (void)salt; (void)saltlen; (void)iter; (void)digest;
    (void)keylen; (void)out; return 0;
}
int RAND_bytes(unsigned char *buf, int num) { (void)buf; (void)num; return 0; }
unsigned char *MD5(const unsigned char *d, size_t n, unsigned char *md) {
    (void)d; (void)n; return md;
}
