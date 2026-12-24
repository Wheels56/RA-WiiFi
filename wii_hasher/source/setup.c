/* Adds the RA-WiiFi cIOS to the d2x cIOS Installer in /apps/d2x-cios-installer.
 * The module (RAWIFI.app) is in this app's own folder; d2x's modules come from the
 * installer's d2x-v11-beta3 folder. The files go in first and ciosmaps.xml changes
 * last, because the installer won't start if its list names a missing file. The
 * original list is kept as ciosmaps-before-rawifi.xml. Installs nothing itself. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "ciosmap.h"
#include "setup.h"
#include "ui.h"
#define printf ui_printf

#define INST "/apps/d2x-cios-installer"
#define LIST "ciosmaps.xml"

static char *load(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	char *b = 0;
	long n;
	if (!f) return 0;
	if (!fseek(f, 0, SEEK_END) && (n = ftell(f)) > 0 && n < 4 << 20 && (b = malloc((size_t)n + 1))) {
		rewind(f);
		if (fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = 0; }
		else { b[n] = 0; *len = (size_t)n; }
	}
	fclose(f);
	return b;
}

static int same(const char *path, const char *d, size_t n)
{
	size_t k = 0;
	char *b = load(path, &k);
	int r = b && k == n && !memcmp(b, d, n);
	free(b);
	return r;
}

/* write and read back; 0 = fine */
static int save(const char *path, const char *d, size_t n)
{
	FILE *f = fopen(path, "wb");
	size_t k;
	if (!f) return -1;
	k = fwrite(d, 1, n, f);
	if (fclose(f) || k != n) return -1;
	return same(path, d, n) ? 0 : -1;
}

/* 1 = written, 0 = it was the same already, -1 = failed */
static int copy(const char *from, const char *to)
{
	size_t n;
	char *b = load(from, &n);
	int r;
	if (!b) { printf("  Can't read %s\n", from); return -1; }
	r = same(to, b, n) ? 0 : save(to, b, n) ? -1 : 1;
	free(b);
	if (r < 0) printf("  Can't write %s\n", to);
	return r;
}

int setup_installer(const char *root)
{
	char from[128], to[128], list[96], tmp[96], kept[96], name[32];
	const char *why;
	char *xml, *out;
	size_t n;
	int i, r, changed = 0;
	struct stat st;

	snprintf(list, sizeof list, "%.8s" INST "/" LIST, root);
	snprintf(tmp, sizeof tmp, "%.8s" INST "/ciosmaps.new", root);
	snprintf(kept, sizeof kept, "%.8s" INST "/ciosmaps-before-rawifi.xml", root);
	if (!(xml = load(list, &n))) {
		/* (stopped between the last two steps of an earlier run) */
		if (!(xml = load(kept, &n))) { printf("  Can't read %s\n", list); return -1; }
	}
	if (strlen(xml) != n || !(out = ciosmap_add(xml, &why))) {
		printf("  Can't use the installer's list: %s.\n  Nothing was changed.\n", strlen(xml) != n ? "it's damaged" : why);
		free(xml);
		return -1;
	}
	snprintf(to, sizeof to, "%.8s" INST "/" CIOS_GROUP, root);
	mkdir(to, 0777);
	for (i = 0; ciosmap_module(xml, i, name); i++) {
		snprintf(from, sizeof from, "%.8s" INST "/" CIOS_STOCK "/%.31s.app", root, name);
		snprintf(to, sizeof to, "%.8s" INST "/" CIOS_GROUP "/%.31s.app", root, name);
		if ((r = copy(from, to)) < 0) goto bad;
		changed |= r;
	}
	snprintf(from, sizeof from, "%.8s/apps/rawifi_hasher/RAWIFI.app", root);
	snprintf(to, sizeof to, "%.8s" INST "/" CIOS_GROUP "/RAWIFI.app", root);
	if ((r = copy(from, to)) < 0) goto bad;
	changed |= r;
	if (!same(list, out, strlen(out))) {
		if (stat(kept, &st) && save(kept, xml, n)) { printf("  Can't back up the installer's list.\n"); goto bad; }
		if (save(tmp, out, strlen(out))) { printf("  Can't write the new list (is the card full or locked?).\n"); goto bad; }
		unlink(list);
		if (rename(tmp, list) && save(list, out, strlen(out))) {
			printf("  Couldn't replace %s.\n  Its original is %s\n", list, kept);
			goto bad;
		}
		changed = 1;
	}
	free(xml); free(out);
	return changed ? 0 : 1;
bad:
	free(xml); free(out);
	return -1;
}
