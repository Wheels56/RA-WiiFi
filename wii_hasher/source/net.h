/* HTTPS requests to RetroAchievements (BearSSL, the same code the cIOS module uses). */
#ifndef NET_H
#define NET_H
#include "ra_https.h"
#define NET_WHY 128
/* post NULL = GET. 0 = a complete reply went to sink (its HTTP status is in res);
 * -1 = failed, and why says so. One at a time: a second thread waits its turn. */
int net_request(const char *host, const char *path, const char *post, ra_sink sink, void *ctx, ra_https_result *res, char why[NET_WHY]);
void net_start(void);
unsigned net_days(void);          /* today, as ra_https counts days (after a request) */
void net_urlenc(char *o, const char *s);
#endif
