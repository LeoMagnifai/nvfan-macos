/* nvfan: fan curve for GeForce RTX cards on macOS with the NullMoth driver.
 * Temperature uses NVIDIA's public RM control. The fan controls are private: their numbers and field offsets were
 * recovered from NVIDIA's libnvidia-ml 620.73.04 run against a fake driver, and are NOT documented by NVIDIA.
 *
 *   sudo nvfan status   read only          sudo nvfan auto   give the fans back to the card
 *   sudo nvfan test     40% for 15 s       sudo nvfan run    follow the curve until stopped
 */
#include <IOKit/IOKitLib.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* ---- curve: edit here ---------------------------------------------------- */
static const struct { int temp, pct; } CURVE[] = { {20,30}, {40,30}, {50,40}, {60,55}, {70,75}, {80,100} };
enum { ON_TEMP = 20, OFF_TEMP = 18, HYSTERESIS = 3, PERIOD_S = 2, REAPPLY_CYCLES = 5, STALL_CYCLES = 10 };

/* ---- RM transport (same protocol NullMoth's Vulkan driver uses) ---------- */
enum { SEL_ESC = 1, SEL_BINDFD = 3, ESC_RM_CONTROL = 0x2A, ESC_RM_ALLOC = 0x2B };
typedef struct { uint32_t hRoot, hParent, hNew, hClass; uint64_t params; uint32_t paramsSize, status; } alloc_t;
typedef struct { uint32_t hClient, hObject, cmd, flags; uint64_t params; uint32_t paramsSize, status; } ctl_t;
typedef struct { uint32_t deviceId, hClientShare, hTargetClient, hTargetDevice, flags, pad; uint64_t vaSize, vaStart, vaLimit; uint32_t vaMode, pad2; } dev_alloc_t;

static io_connect_t conn;
static uint32_t hClient, hDevice = 0xfa000001, hSub = 0xfa000002;

static int esc(uint32_t nr, void *data, size_t size)
{
    uint64_t in = nr; size_t out = size;
    return IOConnectCallMethod(conn, SEL_ESC, &in, 1, data, size, NULL, NULL, data, &out) == KERN_SUCCESS ? 0 : -1;
}

static int rm_alloc(uint32_t parent, uint32_t *obj, uint32_t cls, void *params, uint32_t size)
{
    alloc_t a = { hClient, parent, *obj, cls, (uint64_t)(uintptr_t)params, size, 0 };
    if (esc(ESC_RM_ALLOC, &a, sizeof a) || a.status) { fprintf(stderr, "nvfan: alloc class 0x%x failed, status 0x%x\n", cls, a.status); return -1; }
    *obj = a.hNew;
    return 0;
}

static int rm_ctl(uint32_t obj, uint32_t cmd, void *params, uint32_t size)
{
    ctl_t c = { hClient, obj, cmd, 0, (uint64_t)(uintptr_t)params, size, 0 };
    if (esc(ESC_RM_CONTROL, &c, sizeof c) || c.status) { fprintf(stderr, "nvfan: control 0x%08x failed, status 0x%x\n", cmd, c.status); return -1; }
    return 0;
}

static int rm_open(void)
{
    uint32_t type = 0x4E560000u;                      /* control connection through the accelerator */
    io_service_t svc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("NVAccel"));
    if (!svc) { svc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("NVRM")); type = 0; }
    if (!svc) { fprintf(stderr, "nvfan: NullMoth driver not found\n"); return -1; }
    kern_return_t kr = IOServiceOpen(svc, mach_task_self(), type, &conn);
    IOObjectRelease(svc);
    if (kr != KERN_SUCCESS) { fprintf(stderr, "nvfan: cannot open the driver (0x%08x)\n", kr); return -1; }
    int fd = open("/dev/null", O_RDONLY);
    uint64_t in = (uint64_t)fd;
    IOConnectCallScalarMethod(conn, SEL_BINDFD, &in, 1, NULL, NULL);

    if (rm_alloc(0, &hClient, 0x41 /* NV01_ROOT_CLIENT */, NULL, 0)) return -1;
    uint32_t ids[32]; memset(ids, 0xff, sizeof ids);
    if (rm_ctl(hClient, 0x201, ids, sizeof ids) || ids[0] == 0xffffffffu) { fprintf(stderr, "nvfan: no GPU\n"); return -1; }
    uint32_t info[8] = { ids[0] };
    if (rm_ctl(hClient, 0x205, info, sizeof info)) return -1;
    dev_alloc_t dp; memset(&dp, 0, sizeof dp);
    dp.deviceId = info[2]; dp.hClientShare = hClient;
    if (rm_alloc(hClient, &hDevice, 0x80, &dp, sizeof dp)) return -1;
    uint32_t sub = info[3];
    return rm_alloc(hDevice, &hSub, 0x2080, &sub, sizeof sub);
}

/* ---- temperature (public control) ---------------------------------------- */
static int read_temp(int *out)
{
    static uint32_t p[6 + 32 * 11];                    /* header + 32 instructions of 0x2c bytes */
    memset(p, 0, sizeof p);
    p[0] = 1; p[2] = 0x2c; p[5] = 1;                   /* API version, instruction size, count */
    p[8] = 0x1500;                                     /* GET_STATUS_SENSOR_READING, sensor 0 */
    if (rm_ctl(hSub, 0x20800513, p, sizeof p)) return -1;
    int t = (int)p[10];
    if (!p[7] || p[6] || t < 1 || t > 125) { fprintf(stderr, "nvfan: bad temperature reading (%d)\n", t); return -1; }
    *out = t;
    return 0;
}

/* ---- fans (private controls) --------------------------------------------- */
enum { INFO_SIZE = 1432, RPM_SIZE = 844, CTL_SIZE = 980, MAX_FANS = 16 };
static uint32_t fan_mask;

static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static void wr32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }

static int read_mask(void)
{
    uint8_t p[INFO_SIZE] = {0};
    if (rm_ctl(hSub, 0x2080852e, p, sizeof p)) return -1;
    fan_mask = rd32(p + 0x0c);
    int n = __builtin_popcount(fan_mask);
    if (!fan_mask || fan_mask >> MAX_FANS || n > 4) { fprintf(stderr, "nvfan: unexpected fan mask 0x%x, refusing to continue\n", fan_mask); return -1; }
    return 0;
}

static int read_fans(unsigned rpm[MAX_FANS], unsigned pct[MAX_FANS])
{
    uint8_t p[RPM_SIZE] = {0};
    wr32(p + 4, fan_mask);
    if (rm_ctl(hSub, 0x2080852f, p, sizeof p)) return -1;
    for (int i = 0; i < MAX_FANS; i++) {
        if (!(fan_mask >> i & 1)) continue;
        rpm[i] = rd32(p + 0x14 + i * 0x34);
        pct[i] = (unsigned)(((uint64_t)rd32(p + 0x20 + i * 0x34) * 100 + 32768) >> 16);
        if (rpm[i] > 10000 || pct[i] > 100) { fprintf(stderr, "nvfan: fan %d reads %u rpm, %u%% - layout does not match this card\n", i, rpm[i], pct[i]); return -1; }
    }
    return 0;
}

/* Read the current settings, change only the manual flag and level of one fan, write them back. */
static int set_fan(int i, unsigned pct)
{
    uint8_t p[CTL_SIZE] = {0};
    if (pct < 30) pct = 30;
    if (pct > 100) pct = 100;
    wr32(p + 0x0c, fan_mask);
    if (rm_ctl(hSub, 0x20808530, p, sizeof p)) return -1;
    wr32(p + 0x0c, fan_mask); wr32(p + 0x10, 0);
    p[0x24 + i * 0x3c] = 1;
    wr32(p + 0x28 + i * 0x3c, (pct * 65536u + 50) / 100);
    return rm_ctl(hSub, 0x2080c531, p, sizeof p);
}

static int set_all(unsigned pct)
{
    for (int i = 0; i < MAX_FANS; i++)
        if (fan_mask >> i & 1 && set_fan(i, pct)) return -1;
    return 0;
}

static int set_auto(void)
{
    int bad = 0;
    for (int i = 0; i < MAX_FANS; i++) {
        if (!(fan_mask >> i & 1)) continue;
        uint8_t p[CTL_SIZE] = {0};
        wr32(p + 0x0c, 1u << i); wr32(p + 0x10, 1);
        if (rm_ctl(hSub, 0x20808530, p, sizeof p)) { bad = -1; continue; }
        wr32(p + 0x0c, 1u << i); wr32(p + 0x10, 1);
        if (rm_ctl(hSub, 0x2080c531, p, sizeof p)) bad = -1;
    }
    return bad;
}

/* ---- commands ------------------------------------------------------------ */
static volatile sig_atomic_t stop;
static void on_signal(int s) { (void)s; stop = 1; }

static int show(void)
{
    int t; unsigned rpm[MAX_FANS] = {0}, pct[MAX_FANS] = {0};
    if (read_temp(&t) || read_fans(rpm, pct)) return -1;
    printf("GPU %d C", t);
    for (int i = 0; i < MAX_FANS; i++) if (fan_mask >> i & 1) printf(" | fan %d: %u%%, %u rpm", i, pct[i], rpm[i]);
    printf("\n");
    return 0;
}

static unsigned curve(int t)
{
    const int n = sizeof CURVE / sizeof CURVE[0];
    if (t <= CURVE[0].temp) return CURVE[0].pct;
    for (int i = 1; i < n; i++)
        if (t <= CURVE[i].temp)
            return CURVE[i-1].pct + (CURVE[i].pct - CURVE[i-1].pct) * (t - CURVE[i-1].temp) / (CURVE[i].temp - CURVE[i-1].temp);
    return CURVE[n-1].pct;
}

static int run(void)
{
    int eff = -1000, manual = 0, stall = 0, rc = 0;
    unsigned applied = 0, cycle = 0;
    while (!stop) {
        int t; unsigned rpm[MAX_FANS] = {0}, pct[MAX_FANS] = {0};
        if (read_temp(&t)) { rc = 1; break; }
        if (t >= eff || t <= eff - HYSTERESIS) eff = t;
        unsigned want = (t >= ON_TEMP || (manual && t >= OFF_TEMP)) ? curve(eff) : 0;
        if (want && (want != applied || cycle % REAPPLY_CYCLES == 0)) {
            manual = 1;
            if (set_all(want)) { rc = 1; break; }
            if (want != applied) printf("GPU %d C -> %u%%\n", t, want);
        } else if (!want && manual) {
            if (set_auto()) { rc = 1; break; }
            manual = 0;
            printf("GPU %d C -> automatic\n", t);
        }
        applied = want;
        if (read_fans(rpm, pct)) { rc = 1; break; }
        int still = 0;
        for (int i = 0; i < MAX_FANS; i++) if (fan_mask >> i & 1 && !rpm[i]) still = 1;
        stall = (manual && still) ? stall + 1 : 0;
        if (stall >= STALL_CYCLES) { fprintf(stderr, "nvfan: a fan is not spinning, giving control back to the card\n"); rc = 1; break; }
        cycle++;
        sleep(PERIOD_S);
    }
    if (set_auto()) { fprintf(stderr, "nvfan: COULD NOT restore automatic control - restart the Mac\n"); return 1; }
    printf("automatic control restored\n");
    return rc;
}

int main(int argc, char **argv)
{
    const char *cmd = argc > 1 ? argv[1] : "status";
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (strcmp(cmd, "status") && strcmp(cmd, "test") && strcmp(cmd, "run") && strcmp(cmd, "auto")) { fprintf(stderr, "usage: nvfan status|test|run|auto\n"); return 2; }
    if (strcmp(cmd, "status") && geteuid() != 0) { fprintf(stderr, "nvfan: '%s' needs sudo\n", cmd); return 2; }
    signal(SIGINT, on_signal); signal(SIGTERM, on_signal); signal(SIGHUP, on_signal);
    if (rm_open() || read_mask()) return 1;
    if (!strcmp(cmd, "status")) return show() ? 1 : 0;
    if (!strcmp(cmd, "auto")) return set_auto() ? 1 : 0;
    if (show()) return 1;                              /* never write unless every reading is plausible */
    if (!strcmp(cmd, "run")) return run();
    int rc = 0;
    printf("setting 40%% for 15 seconds\n");
    if (set_all(40)) rc = 1;
    for (int k = 0; k < 5 && !stop && !rc; k++) { sleep(3); if (show()) rc = 1; }
    if (set_auto()) { fprintf(stderr, "nvfan: COULD NOT restore automatic control - restart the Mac\n"); return 1; }
    printf("automatic control restored\n");
    return rc;
}
