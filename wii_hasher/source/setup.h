/* First-time setup: gets the d2x cIOS Installer ready to install the RA-WiiFi cIOS. */
#ifndef SETUP_H
#define SETUP_H
/* root: "sd:" or "usb1:". 0 done, 1 it was ready already, -1 failed (said why on the screen) */
int setup_installer(const char *root);
#endif
