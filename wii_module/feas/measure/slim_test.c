/* Feed each set through json_slim in random 1..1460-byte pieces, in place. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../json_slim.h"
int main(int argc, char** argv)
{
  int a;
  srand(12345);
  for (a = 2; a < argc; a++) {
    char path[512]; FILE* f; long n, off = 0, w = 0; char* buf; slim_t s;
    snprintf(path, sizeof path, "%s", argv[a]);
    f = fopen(path, "rb"); fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    buf = malloc(n); fread(buf, 1, n, f); fclose(f);
    slim_init(&s);
    {
      /* options from the environment: SLIM_UNLOCKED="id,id,...", SLIM_RP="text" */
      static unsigned long ids[4096]; unsigned n = 0; const char* e = getenv("SLIM_UNLOCKED");
      while (e && *e && n < 4096) { ids[n++] = strtoul(e, (char**)&e, 10); if (*e == ',') e++; }
      s.unlocked = ids; s.n_unlocked = n;
      s.rp_text = getenv("SLIM_RP");
    }
    while (off < n) {
      long k = 1 + rand() % 1460; if (k > n - off) k = n - off;
      w += (long)slim_feed(&s, buf + off, (size_t)k, buf + w);   /* written behind the read point */
      off += k;
    }
    snprintf(path, sizeof path, "%s/%s", argv[1], strrchr(argv[a], '/') ? strrchr(argv[a], '/') + 1 : argv[a]);
    f = fopen(path, "wb"); fwrite(buf, 1, w, f); fclose(f);
    printf("%s: %ld -> %ld bytes, %u neutralized\n", path, n, w, s.n_neutralized);
    free(buf);
  }
  return 0;
}
