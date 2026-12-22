/* Adds the RA-WiiFi cIOS to the d2x cIOS Installer's ciosmaps.xml. */
#ifndef CIOSMAP_H
#define CIOSMAP_H
#define CIOS_GROUP "d2x-v11-beta3-ra"
#define CIOS_STOCK "d2x-v11-beta3"
/* xml: the installer's file, 0-terminated. Returns a new malloc'd text with our
 * group (an older one of ours is replaced; everything else stays as it was), or 0
 * with *why set. */
char *ciosmap_add(const char *xml, const char **why);
/* name of the i-th module file the stock base 56 needs (without .app), 0 = no more */
const char *ciosmap_module(const char *xml, int i, char name[32]);
#endif
