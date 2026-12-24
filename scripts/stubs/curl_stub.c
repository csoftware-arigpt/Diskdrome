/* Link-time stub for libcurl.so.4 (the device ships the real library in
 * /usr/lib).  Only used to satisfy the linker; never packaged.
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0
 */
typedef void CURL;
struct curl_slist { char *data; struct curl_slist *next; };

int curl_global_init(long flags) { (void)flags; return 0; }
CURL *curl_easy_init(void) { return 0; }
void curl_easy_cleanup(CURL *curl) { (void)curl; }
int curl_easy_setopt(CURL *curl, int option, ...) { (void)curl; (void)option; return 0; }
int curl_easy_perform(CURL *curl) { (void)curl; return 0; }
int curl_easy_getinfo(CURL *curl, int info, ...) { (void)curl; (void)info; return 0; }
const char *curl_easy_strerror(int code) { (void)code; return "stub"; }
struct curl_slist *curl_slist_append(struct curl_slist *list, const char *data) { (void)data; return list; }
void curl_slist_free_all(struct curl_slist *list) { (void)list; }
