/* Presses the buttons in a test build (X="-DTEST_DRIVE_ON_SD -DTEST_BUTTONS='\"...\"'"): one letter
 * a second, '.' = wait, 's' = save the picture to usb1:/shotN.bin (YUYV). See ui.h for the buttons. */
#ifndef TEST_BUTTONS
#define TEST_BUTTONS "-....sA....sAuuuuuA....sH"
#endif
static u32 test_button(void)
{
	static const char k[] = "AB12+-Hudlr";
	static const char *t = TEST_BUTTONS;
	static int wait, shot;
	const char *q;
	if (++wait < 60 || !*t) return 0;
	wait = 0;
	if (*t == 's') {
		char p[32];
		FILE *f;
		snprintf(p, sizeof p, "usb1:/shot%d.bin", shot++ & 63);
		if ((f = fopen(p, "wb"))) { fwrite(MEM_K1_TO_K0(xfb[g_back ^ 1]), 1, SCR_W * SCR_H * 2, f); fclose(f); }
	}
	q = strchr(k, *t++);
	return q ? 1u << (q - k) : 0;
}
