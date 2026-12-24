/* config.c - Diskdrome settings encrypted on the SD card (AES-256-GCM, device-bound key)
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0
 */
#include "app.h"
#include "crypto.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>

Config cfg;

/* unchanged since the first release so migrated config.enc files keep decrypting */
static const char PEPPER[] = "NavidromeDisc|snowsky-disc|v1|7f3c9a51";

void config_defaults(void) {
    memset(&cfg, 0, sizeof cfg);
    cfg.server_mode = 0; /* auto */
    cfg.scrobble = 1;
    cfg.cache_mb = 1024;
}

int is_http_url(const char *s) {
    if (!s) return 0;
    if (strncasecmp(s, "http://", 7) == 0 && s[7]) return 1;
    if (strncasecmp(s, "https://", 8) == 0 && s[8]) return 1;
    return 0;
}

static void read_trim(const char *path, char *out, size_t n) {
    out[0] = 0;
    char *d = read_file(path, NULL);
    if (!d) return;
    copy_str(out, n, d);
    free(d);
    size_t l = strlen(out);
    while (l > 0 && (out[l - 1] == '\n' || out[l - 1] == '\r' || out[l - 1] == ' ')) out[--l] = 0;
}

void device_fp(char *out, size_t n) {
    char mac[64] = "", sn[64] = "";
    read_trim("/sys/class/net/wlan0/address", mac, sizeof mac);
    read_trim("/usr/data/fiio/sn.txt", sn, sizeof sn);
    if (!mac[0] && !sn[0]) {
        read_trim("/proc/cpuinfo", mac, 32);
    }
    snprintf(out, n, "%s|%s", mac, sn);
}

static int derive_key(const unsigned char *salt, size_t saltlen, unsigned char key[32]) {
    char fp[160];
    device_fp(fp, sizeof fp);
    char pass[512];
    int plen = snprintf(pass, sizeof pass, "%s|%s", fp, PEPPER);
    if (plen < 0 || plen >= (int)sizeof pass) return -1;
    return PKCS5_PBKDF2_HMAC(pass, plen, salt, (int)saltlen, 10000, EVP_sha256(), 32, key) == 1 ? 0 : -1;
}

static int aes_encrypt(const unsigned char key[32], const unsigned char iv[12],
                       const unsigned char *in, int inlen,
                       unsigned char *out, unsigned char tag[16]) {
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return -1;
    int ok = 0, outl = 0, finl = 0;
    if (EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) != 1) goto done;
    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, NULL) != 1) goto done;
    if (EVP_EncryptInit_ex(ctx, NULL, NULL, key, iv) != 1) goto done;
    if (EVP_EncryptUpdate(ctx, out, &outl, in, inlen) != 1) goto done;
    if (EVP_EncryptFinal_ex(ctx, out + outl, &finl) != 1) goto done;
    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, 16, tag) != 1) goto done;
    ok = 1;
done:
    EVP_CIPHER_CTX_free(ctx);
    return ok ? outl + finl : -1;
}

static int aes_decrypt(const unsigned char key[32], const unsigned char iv[12],
                       const unsigned char *in, int inlen,
                       const unsigned char tag[16], unsigned char *out) {
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return -1;
    int ok = 0, outl = 0, finl = 0;
    if (EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) != 1) goto done;
    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, NULL) != 1) goto done;
    if (EVP_DecryptInit_ex(ctx, NULL, NULL, key, iv) != 1) goto done;
    if (EVP_DecryptUpdate(ctx, out, &outl, in, inlen) != 1) goto done;
    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, 16, (void *)tag) != 1) goto done;
    if (EVP_DecryptFinal_ex(ctx, out + outl, &finl) != 1) goto done;
    ok = 1;
done:
    EVP_CIPHER_CTX_free(ctx);
    return ok ? outl + finl : -1;
}

static void strip_nl(char *s) {
    for (char *p = s; *p; p++) if (*p == '\n' || *p == '\r') *p = ' ';
    size_t l = strlen(s);
    while (l > 0 && s[l - 1] == ' ') s[--l] = 0;
}

int config_save(void) {
    mkdir_p(APP_ROOT);
    strip_nl(cfg.local_url); strip_nl(cfg.global_url);
    strip_nl(cfg.user); strip_nl(cfg.pass);
    char plain[1400];
    int n = snprintf(plain, sizeof plain,
                     "local=%s\nglobal=%s\nuser=%s\npass=%s\nmode=%d\nscrobble=%d\ncache_mb=%d\n",
                     cfg.local_url, cfg.global_url, cfg.user, cfg.pass,
                     cfg.server_mode, cfg.scrobble, cfg.cache_mb);
    if (n <= 0 || n >= (int)sizeof plain) return -1;
    unsigned char salt[16], iv[12], tag[16], key[32];
    if (RAND_bytes(salt, 16) != 1 || RAND_bytes(iv, 12) != 1) return -1;
    if (derive_key(salt, sizeof salt, key) != 0) return -1;
    unsigned char ct[1500];
    int ctlen = aes_encrypt(key, iv, (const unsigned char *)plain, n, ct, tag);
    if (ctlen < 0) return -1;
    unsigned char blob[8 + 16 + 12 + 16 + 4 + 1500];
    size_t o = 0;
    memcpy(blob + o, "NDSC\x01\x00\x00\x00", 8); o += 8;
    memcpy(blob + o, salt, 16); o += 16;
    memcpy(blob + o, iv, 12); o += 12;
    memcpy(blob + o, tag, 16); o += 16;
    blob[o++] = (unsigned char)(ctlen & 255);
    blob[o++] = (unsigned char)((ctlen >> 8) & 255);
    blob[o++] = (unsigned char)((ctlen >> 16) & 255);
    blob[o++] = (unsigned char)((ctlen >> 24) & 255);
    memcpy(blob + o, ct, (size_t)ctlen); o += (size_t)ctlen;
    return write_file_atomic(CFG_PATH, blob, o);
}

/* returns 1 loaded, 0 no file, -1 corrupt/wrong device */
int config_load(void) {
    config_defaults();
    size_t len = 0;
    char *d = read_file(CFG_PATH, &len);
    if (!d) return 0;
    int ret = -1;
    if (len < 56 || memcmp(d, "NDSC\x01", 5) != 0) goto done;
    const unsigned char *p = (const unsigned char *)d;
    const unsigned char *salt = p + 8;
    const unsigned char *iv = p + 24;
    const unsigned char *tag = p + 36;
    int ctlen = p[52] | (p[53] << 8) | (p[54] << 16) | (p[55] << 24);
    if (ctlen <= 0 || (size_t)ctlen + 56 != len) goto done;
    unsigned char key[32];
    if (derive_key(salt, 16, key) != 0) goto done;
    char plain[1501];
    int plen = aes_decrypt(key, iv, p + 56, ctlen, tag, (unsigned char *)plain);
    if (plen <= 0 || plen >= (int)sizeof plain) goto done;
    plain[plen] = 0;
    Config tmp;
    memset(&tmp, 0, sizeof tmp);
    tmp.scrobble = 1; tmp.cache_mb = 1024;
    char *save = NULL;
    for (char *line = strtok_r(plain, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        const char *k = line, *v = eq + 1;
        if (!strcmp(k, "local")) copy_str(tmp.local_url, sizeof tmp.local_url, v);
        else if (!strcmp(k, "global")) copy_str(tmp.global_url, sizeof tmp.global_url, v);
        else if (!strcmp(k, "user")) copy_str(tmp.user, sizeof tmp.user, v);
        else if (!strcmp(k, "pass")) copy_str(tmp.pass, sizeof tmp.pass, v);
        else if (!strcmp(k, "mode")) tmp.server_mode = atoi(v);
        else if (!strcmp(k, "scrobble")) tmp.scrobble = atoi(v);
        else if (!strcmp(k, "cache_mb")) tmp.cache_mb = atoi(v);
    }
    cfg = tmp;
    if (cfg.server_mode < 0 || cfg.server_mode > 2) cfg.server_mode = 0;
    if (cfg.cache_mb < 64) cfg.cache_mb = 1024;
    ret = 1;
done:
    free(d);
    return ret;
}
