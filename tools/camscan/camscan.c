/* SPDX-License-Identifier: GPL-3.0-or-later
 * camscan: READ ONLY search for the camera angles (UE4 FRotator: pitch, yaw, roll)
 * of Stellar Blade PPSA13195. Nothing is written into the game.
 * Page table access follows src/kbm_gta6.c (proc_cr3, from VI-Patch).
 * Log: /data/camscan.txt
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <ps5/kernel.h>

#define TITLE_ID "PPSA13195"
#ifndef LOG_PATH
#define LOG_PATH "/data/camscan.txt"
#endif
#define MAX_CAND  3000000u
#define CHUNK     0x10000u
#define MAX_BYTES (14ull << 30)

int sceKernelGetAppInfo(pid_t pid, void *info);
typedef struct { char unused[45]; char message[3075]; } Notify;
int sceKernelSendNotificationRequest(int dev, Notify *n, size_t len, int blocking);

typedef struct { uint64_t va; float pitch, yaw; } Cand;

static FILE *g_log;
static pid_t g_pid;
static uint64_t g_cr3, g_dmap, g_bytes;
static Cand *g_c;
static uint32_t g_n;
static int g_overflow;

static void say(int popup, const char *fmt, ...) {
    Notify n;
    memset(&n, 0, sizeof(n));
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(n.message, sizeof(n.message), fmt, ap);
    va_end(ap);
    if (g_log) { fprintf(g_log, "%s\n", n.message); fflush(g_log); }
    if (popup) sceKernelSendNotificationRequest(0, &n, sizeof(n), 0);
}

static int title_of(pid_t pid, char out[16]) {
    uint8_t info[0x100];
    memset(info, 0, sizeof(info));
    if (sceKernelGetAppInfo(pid, info)) return -1;
    for (size_t i = 0; i + 9 <= sizeof(info); i++) {
        size_t k;
        for (k = 0; k < 9; k++) {
            uint8_t c = info[i + k];
            if (k < 4 ? (c < 'A' || c > 'Z') : (c < '0' || c > '9')) break;
        }
        if (k == 9) { memcpy(out, info + i, 9); out[9] = '\0'; return 0; }
    }
    return -1;
}

static pid_t find_game(void) {
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0 };
    size_t sz = 0;
    if (sysctl(mib, 4, NULL, &sz, NULL, 0) || !sz) return -1;
    sz += sz / 4;
    uint8_t *buf = malloc(sz);
    if (!buf) return -1;
    if (sysctl(mib, 4, buf, &sz, NULL, 0)) { free(buf); return -1; }
    pid_t found = -1;
    char tid[16];
    for (uint8_t *p = buf; p < buf + sz;) {
        struct kinfo_proc *ki = (struct kinfo_proc *)p;
        if (ki->ki_structsize <= 0) break;
        p += ki->ki_structsize;
        if (ki->ki_pid <= 0 || strncmp(ki->ki_comm, "eboot.bin", 9)) continue;
        if (!title_of(ki->ki_pid, tid) && !strcmp(tid, TITLE_ID)) { found = ki->ki_pid; break; }
    }
    free(buf);
    return found;
}

static uint64_t proc_cr3(pid_t pid, uint64_t *dmap) {
    intptr_t proc = kernel_get_proc(pid);
    if (!proc || !KERNEL_OFFSET_VMSPACE_VM_PMAP) return 0;
    uint64_t vms = (uint64_t)kernel_getlong(proc + KERNEL_OFFSET_PROC_P_VMSPACE);
    uint64_t d[2];
    if (!vms || kernel_copyout((intptr_t)(vms + KERNEL_OFFSET_VMSPACE_VM_PMAP + 32), d, sizeof(d))) return 0;
    if (dmap) *dmap = d[0] - d[1];
    return d[1];
}

static int alive(void) { return proc_cr3(g_pid, NULL) == g_cr3; }

/* plausible UE4 camera: roll 0, pitch in the 0..360 or -90..90 form, yaw within a turn */
static int plausible(float p, float y, float r) {
    if (r != 0.0f) return 0;
    if (!((p >= -90.0f && p <= 90.0f) || (p >= 270.0f && p < 360.0f))) return 0;
    if (!(y >= -360.0f && y <= 360.0f)) return 0;
    return fabsf(p) >= 0.01f && fabsf(y) >= 0.01f;
}

static void scan_block(uint64_t va, uint64_t pa, uint64_t len) {
    static union { uint8_t b[CHUNK]; float f[CHUNK / 4]; } u;
    while (len && g_bytes < MAX_BYTES) {
        size_t c = len > CHUNK ? CHUNK : (size_t)len;
        if (kernel_copyout((intptr_t)(g_dmap + pa), u.b, c) == 0) {
            for (size_t i = 0; i + 3 <= c / 4; ++i) {
                if (!plausible(u.f[i], u.f[i + 1], u.f[i + 2])) continue;
                if (g_n == MAX_CAND) { g_overflow = 1; break; }
                g_c[g_n].va = va + i * 4;
                g_c[g_n].pitch = u.f[i];
                g_c[g_n].yaw = u.f[i + 1];
                ++g_n;
            }
        }
        if ((g_bytes >> 30) != ((g_bytes + c) >> 30))
            say(1, "فحصت %llu جيجا، المرشحين %u. لا تتحرك", (unsigned long long)((g_bytes + c) >> 30), g_n);
        g_bytes += c; va += c; pa += c; len -= c;
    }
}

/* Every user, writable, cacheable page of the game. */
static void walk(uint64_t table_pa, int shift, uint64_t va_base) {
    uint64_t t[512];
    if (kernel_copyout((intptr_t)(g_dmap + table_pa), t, sizeof(t))) return;
    int count = shift == 39 ? 256 : 512;                    /* 256: user half only */
    for (int i = 0; i < count && g_bytes < MAX_BYTES; ++i) {
        uint64_t e = t[i];
        if ((e & 7) != 7) continue;                         /* present, writable, user */
        uint64_t va = va_base | ((uint64_t)i << shift);
        if (shift == 12 || (e & 0x80)) {
            if (e & 0x18) continue;                         /* uncached / device memory */
            uint64_t size = 1ull << shift;
            scan_block(va, e & 0x000ffffffffff000ull & ~(size - 1), size);
        } else {
            walk(e & 0x000ffffffffff000ull, shift - 9, va);
        }
    }
}

static uint64_t v2p(uint64_t va) {
    uint64_t e = g_cr3 & 0x000ffffffffff000ull;
    for (int sh = 39; sh >= 12; sh -= 9) {
        e = (uint64_t)kernel_getlong((intptr_t)(g_dmap + e + ((va >> sh) & 0x1ff) * 8));
        if (!(e & 1)) return (uint64_t)-1;
        if ((e & 0x80) || sh == 12) {
            e &= (1ull << 52) - (1ull << sh);
            return e | (va & ((1ull << sh) - 1));
        }
        e &= 0x000ffffffffff000ull;
    }
    return (uint64_t)-1;
}

static float turn(float a, float b) {                       /* |a-b| in degrees, wrapped */
    float d = fabsf(fmodf(a - b, 360.0f));
    return d > 180.0f ? 360.0f - d : d;
}

enum { STILL, YAW, PITCH };

/* Keep the candidates that behaved like the camera. */
static void filter(int want) {
    static union { uint8_t b[0x1000]; float f[0x400]; } pg;
    uint64_t cached = 1;                                    /* never a page address */
    int ok = 0;
    uint32_t out = 0;
    for (uint32_t i = 0; i < g_n; ++i) {
        uint64_t page = g_c[i].va & ~0xfffull;
        if (page != cached) {
            cached = page;
            uint64_t pa = v2p(page);
            ok = pa != (uint64_t)-1 && kernel_copyout((intptr_t)(g_dmap + pa), pg.b, sizeof(pg)) == 0;
        }
        if (!ok) continue;
        size_t k = (g_c[i].va & 0xfff) / 4;
        if (k + 3 > 0x400) continue;
        float p = pg.f[k], y = pg.f[k + 1], r = pg.f[k + 2];
        if (r != 0.0f || !isfinite(p) || !isfinite(y) || fabsf(p) >= 360.0f || fabsf(y) > 360.0f) continue;
        float dp = turn(p, g_c[i].pitch), dy = turn(y, g_c[i].yaw);
        if (want == STILL && (dp > 0.05f || dy > 0.05f)) continue;
        if (want == YAW && (dy < 5.0f || dp > 3.0f)) continue;
        if (want == PITCH && (dp < 5.0f || dy > 3.0f)) continue;
        g_c[out].va = g_c[i].va;
        g_c[out].pitch = p;
        g_c[out].yaw = y;
        ++out;
    }
    g_n = out;
}

static int step(int want, const char *what, int seconds) {
    say(1, "%s (%d ث)", what, seconds);
    sleep((unsigned)seconds);
    if (!alive()) { say(1, "اللعبة انقفلت"); return 0; }
    say(1, "أقرأ الحين، لا تلمس");
    filter(want);
    say(0, "  -> %u candidates", g_n);
    return g_n > 0;
}

int main(void) {
    g_log = fopen(LOG_PATH, "w");
    g_pid = find_game();
    if (g_pid <= 0) { say(1, "ستيلر بليد (%s) مو شغالة", TITLE_ID); return 1; }
    g_cr3 = proc_cr3(g_pid, &g_dmap);
    if (!g_cr3) { say(1, "ما أقدر أقرأ الذاكرة على هذا الإصدار"); return 1; }
    g_c = malloc((size_t)MAX_CAND * sizeof(Cand));
    if (!g_c) { say(1, "الذاكرة ما تكفي"); return 1; }

    say(1, "ادخل اللعب وميل الكاميرا شوي لتحت ثم ارفع يدك (30 ث)");
    sleep(30);
    say(1, "الفحص الأول ممكن يطول دقائق. لا تلمس");
    walk(g_cr3 & 0x000ffffffffff000ull, 39, 0);
    say(1, "خلص الفحص: %llu ميجا، المرشحين %u%s", (unsigned long long)(g_bytes >> 20), g_n,
        g_overflow ? " (القائمة امتلت)" : "");

    int ok = g_n > 0 && step(STILL, "ارفع يدك", 8);
    for (int round = 1; round <= 2 && ok; ++round) {
        ok = step(YAW, "لف الكاميرا يسار ربع لفة ثم وقف", 10)
          && step(STILL, "ارفع يدك", 8)
          && step(PITCH, "ناظر فوق شوي ثم وقف", 10)
          && step(STILL, "ارفع يدك", 8)
          && step(YAW, "لف الكاميرا يمين ثم وقف", 10)
          && step(PITCH, "ناظر تحت شوي ثم وقف", 10);
    }
    say(0, "RESULT %u candidates", g_n);
    for (uint32_t i = 0; i < g_n && i < 200; ++i)
        say(0, "  0x%012llx pitch=%.3f yaw=%.3f", (unsigned long long)g_c[i].va, g_c[i].pitch, g_c[i].yaw);
    say(1, "خلصت. المرشحين %u. ارسل الملف /data/camscan.txt", g_n);
    free(g_c);
    if (g_log) fclose(g_log);
    return 0;
}
