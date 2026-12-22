/* The same change as installer/make_installer.py, byte for byte: a copy of
 * d2x-v11-beta3's base 56 with one more module, as a group of its own. The
 * installer refuses the whole file if a count in it is wrong, so anything
 * unexpected here is an error and never a guess. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ciosmap.h"

typedef struct { const char *s, *e; } span;

static const char *find(span in, const char *what)
{
	size_t n = strlen(what);
	const char *p;
	for (p = in.s; p + n <= in.e; p++) if (!memcmp(p, what, n)) return p;
	return 0;
}

/* from "open" to the end of the next "close" */
static int block(span in, const char *open, const char *close, span *out)
{
	const char *a = find(in, open), *b;
	span rest;
	if (!a) return 0;
	rest.s = a; rest.e = in.e;
	if (!(b = find(rest, close))) return 0;
	out->s = a; out->e = b + strlen(close);
	return 1;
}

/* the number in key="..." */
static int number(span in, const char *key, int *v, span *digits)
{
	const char *p = find(in, key), *q;
	if (!p) return 0;
	p += strlen(key);
	for (*v = 0, q = p; q < in.e && *q >= '0' && *q <= '9' && q - p < 7; q++) *v = *v * 10 + (*q - '0');
	if (q == p || q >= in.e || *q != '"') return 0;
	digits->s = p; digits->e = q;
	return 1;
}

static int stock_base(span all, span *group, span *base)
{
	return block(all, "<ciosgroup name=\"" CIOS_STOCK "\" ", "</ciosgroup>", group)
	    && block(*group, "<base ios=\"56\" ", "</base>", base);
}

const char *ciosmap_module(const char *xml, int i, char name[32])
{
	span all = { xml, xml + strlen(xml) }, g, b;
	const char *p;
	if (!stock_base(all, &g, &b)) return 0;
	for (; (p = find(b, "module=\"")); i--) {
		int n = 0;
		p += 8;
		while (p + n < b.e && p[n] != '"') n++;
		if (n < 1 || n > 31) return 0;
		if (!i) { memcpy(name, p, (size_t)n); name[n] = 0; return strpbrk(name, "/\\:.") ? 0 : name; }
		b.s = p + n;
	}
	return 0;
}

typedef struct { char *p; size_t n; } buf;
static void add(buf *o, const char *s, const char *e) { memcpy(o->p + o->n, s, (size_t)(e - s)); o->n += (size_t)(e - s); }
static void adds(buf *o, const char *s) { add(o, s, s + strlen(s)); }
static void addn(buf *o, const char *fmt, int v) { char t[24]; snprintf(t, sizeof t, fmt, v); adds(o, t); }

/* t: the text with plain \n line ends */
static char *build(span t, const char **why)
{
	span old, g, b, d, dc, dm, dv, tag;
	int groups, contents, modules, version, id, top = 0, had;
	const char *p, *q, *end;
	buf o;

	*why = "ciosmaps.xml isn't one this app knows";
	if (!block(t, "<ciosmaps ", ">", &tag) || !number(tag, "ciosgroupscount=\"", &groups, &d)) return 0;
	if (!(end = find(t, "</ciosmaps>"))) return 0;
	had = block(t, "\t<ciosgroup name=\"" CIOS_GROUP "\"", "</ciosgroup>\n", &old);
	if (!had && find(t, "<ciosgroup name=\"" CIOS_GROUP "\"")) return 0;
	if (!stock_base(t, &g, &b)) { *why = "it has no d2x-v11-beta3 with base 56 (is it d2x v11 beta3, for the Wii?)"; return 0; }
	if (!block(g, "<ciosgroup ", ">", &tag) || !number(tag, " version=\"", &version, &dv)) return 0;
	if (!block(b, "<base ", ">", &tag) || !number(tag, "contentscount=\"", &contents, &dc)
	    || !number(tag, "modulescount=\"", &modules, &dm) || dc.e > dm.s) return 0;
	for (p = b.s; (p = find((span){ p, b.e }, "<content id=\"0x")); p = q) {
		id = (int)strtol(p + 13, (char **)&q, 16);
		if (*q != '"' || id < 0 || id > 0xFFFF) return 0;
		if (id > top) top = id;
	}
	/* the indentation of the <content> lines */
	if (!(p = find(b, "\t<content")) || !top) return 0;
	for (q = p + 1; p > b.s && *p == '\t'; p--) ;
	if (*p != '\n') return 0;
	dv.s = p; dv.e = q;                                /* "\n\t\t\t" */
	for (q = b.e - strlen("</base>"); strchr(" \t\r\n", q[-1]); q--) ;

	if (!(o.p = malloc((size_t)(t.e - t.s) + (size_t)(b.e - b.s) + 512))) { *why = "out of memory"; return 0; }
	o.n = 0;
	add(&o, t.s, d.s); addn(&o, "%d", had ? groups : groups + 1);
	if (had && old.s < end) { add(&o, d.e, old.s); add(&o, old.e, end); }
	else add(&o, d.e, end);
	adds(&o, "\t<ciosgroup name=\"" CIOS_GROUP "\""); addn(&o, " version=\"%d\"", version);
	adds(&o, " basescount=\"1\">\n\t\t<!-- RA-WiiFi: d2x-v11-beta3 base 56 + RetroAchievements over Wi-Fi module -->\n\t\t");
	add(&o, b.s, dc.s); addn(&o, "%d", contents + 1);
	add(&o, dc.e, dm.s); addn(&o, "%d", modules + 1);
	add(&o, dm.e, q); add(&o, dv.s, dv.e);
	addn(&o, "<content id=\"0x%x\"", top + 1);
	adds(&o, " module=\"RAWIFI\" tmdmoduleid=\"-1\"/>\n\t\t</base>\n\t</ciosgroup>\n");
	add(&o, end, t.e);
	o.p[o.n] = 0;
	return o.p;
}

char *ciosmap_add(const char *xml, const char **why)
{
	size_t n = strlen(xml), i, k = 0, lines = 0;
	int crlf = strstr(xml, "\r\n") != 0;
	char *t = malloc(n + 1), *r, *w;
	*why = "out of memory";
	if (!t) return 0;
	for (i = 0; i < n; i++) if (!(xml[i] == '\r' && xml[i + 1] == '\n')) t[k++] = xml[i];
	t[k] = 0;
	r = build((span){ t, t + k }, why);
	free(t);
	if (!r || !crlf) return r;
	for (i = 0; r[i]; i++) lines += r[i] == '\n';
	if ((w = malloc(i + lines + 1))) {
		for (i = k = 0; r[i]; i++) { if (r[i] == '\n') w[k++] = '\r'; w[k++] = r[i]; }
		w[k] = 0;
	}
	free(r);
	return w;
}
