/* PC test of setup.c: setup_test ROOT runs it on ROOT/apps/... */
#include <stdio.h>
#include <unistd.h>
#include "../source/setup.h"
int main(int n, char **a) { return n < 2 || chdir(a[1]) ? 9 : printf("result %d\n", setup_installer(".")) < 0; }
