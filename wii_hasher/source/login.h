#ifndef HASHER_LOGIN_H
#define HASHER_LOGIN_H
void hasher_login(void);
int  hasher_signed_in(char *user, int cap);   /* 1 if a saved sign-in exists (name copied) */
long hasher_gameid(const char *hash);         /* RA game ID (with RA's flags), 0 unknown, -1 error */
#endif
