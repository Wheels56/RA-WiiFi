#ifndef HASHER_LOGIN_H
#define HASHER_LOGIN_H
void hasher_login(void);
int  hasher_signed_in(char *user, int cap);   /* 1 if a saved sign-in exists (name copied) */
int  hasher_account(char *user, int cap, char *token, int tcap);   /* the same, with the token */
int  hasher_save_authorities(void);           /* for the module: who may vouch for RA's server; 0 = saved */
long hasher_gameid(const char *hash);         /* RA game ID (with RA's flags), 0 unknown, -1 error */
#endif
