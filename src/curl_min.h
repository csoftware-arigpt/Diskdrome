/* Minimal libcurl declarations (device ships libcurl.so.4.6.0 / curl 7.68)
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0
 */
#ifndef CURL_MIN_H
#define CURL_MIN_H

typedef void CURL;
typedef struct curl_slist { char *data; struct curl_slist *next; } curl_slist;
typedef int CURLcode;
typedef int CURLoption;

#define CURLE_OK 0
#define CURL_GLOBAL_DEFAULT 3

#define CURLOPT_WRITEDATA       10001
#define CURLOPT_URL             10002
#define CURLOPT_WRITEFUNCTION   20011
#define CURLOPT_TIMEOUT         13
#define CURLOPT_CONNECTTIMEOUT  78
#define CURLOPT_FOLLOWLOCATION  52
#define CURLOPT_SSL_VERIFYPEER  64
#define CURLOPT_SSL_VERIFYHOST  81
#define CURLOPT_CAINFO          10065
#define CURLOPT_CAPATH          10097
#define CURLOPT_NOSIGNAL        99
#define CURLOPT_USERAGENT       10018
#define CURLOPT_HTTPHEADER      10023
#define CURLOPT_LOW_SPEED_LIMIT 19
#define CURLOPT_LOW_SPEED_TIME  20
#define CURLOPT_PROGRESSFUNCTION 20056
#define CURLOPT_PROGRESSDATA    10057
#define CURLOPT_NOPROGRESS      43
#define CURLINFO_RESPONSE_CODE  0x200002

CURLcode curl_global_init(long flags);
CURL *curl_easy_init(void);
void curl_easy_cleanup(CURL *curl);
CURLcode curl_easy_setopt(CURL *curl, CURLoption option, ...);
CURLcode curl_easy_perform(CURL *curl);
CURLcode curl_easy_getinfo(CURL *curl, int info, ...);
const char *curl_easy_strerror(CURLcode code);
struct curl_slist *curl_slist_append(struct curl_slist *list, const char *data);
void curl_slist_free_all(struct curl_slist *list);

#endif
