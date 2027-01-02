/* Host-side stand-in for the few libnx calls app.c uses, so the application
 * logic can be exercised on a PC against the real hub. NOT used on console.
 * It mimics a journaled save archive: writes are only kept after
 * fsdevCommitDevice(); unmounting without a commit rolls back. */
#ifndef STUB_SWITCH_H
#define STUB_SWITCH_H
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <limits.h>
#include <sys/stat.h>

typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int32_t s32; typedef int64_t s64; typedef u32 Result;
#define R_FAILED(r) ((r) != 0)
#define R_SUCCEEDED(r) ((r) == 0)

#define ACC_USER_LIST_SIZE 8
typedef struct { u64 uid[2]; } AccountUid;
typedef struct { int idx; } AccountProfile;
typedef struct { AccountUid uid; u64 last_edit; char nickname[0x20]; u8 pad[8]; } AccountProfileBase;
typedef struct { u8 data[0x80]; } AccountUserData;

typedef enum { FsSaveDataSpaceId_User = 1 } FsSaveDataSpaceId;
typedef enum { FsSaveDataType_System = 0, FsSaveDataType_Account = 1, FsSaveDataType_Bcat = 2,
               FsSaveDataType_Device = 3, FsSaveDataType_Temporary = 4, FsSaveDataType_Cache = 5 } FsSaveDataType;
typedef struct {
    u64 application_id; AccountUid uid; u64 system_save_data_id;
    u32 save_data_type; u32 save_data_rank; u16 save_data_index;
} FsSaveDataAttribute;
typedef struct { char dir[PATH_MAX]; } FsFileSystem;

static const char *stub_user_names(void) {
    const char *e = getenv("SS_STUB_USERS");
    return e ? e : "Alex,Sam";
}
static Result accountListAllUsers(AccountUid *out, s32 n, s32 *total) {
    char buf[256], *tok, *sv = NULL;
    int i = 0;
    snprintf(buf, sizeof buf, "%s", stub_user_names());
    for (tok = strtok_r(buf, ",", &sv); tok && i < n; tok = strtok_r(NULL, ",", &sv), i++) {
        out[i].uid[0] = (u64)(i + 1);
        out[i].uid[1] = 0;
    }
    *total = i;
    return 0;
}
static Result accountGetProfile(AccountProfile *p, AccountUid uid) {
    p->idx = (int)uid.uid[0] - 1;
    return 0;
}
static Result accountProfileGet(AccountProfile *p, AccountUserData *ud, AccountProfileBase *b) {
    char buf[256], *tok, *sv = NULL;
    int i = 0;
    (void)ud;
    snprintf(buf, sizeof buf, "%s", stub_user_names());
    for (tok = strtok_r(buf, ",", &sv); tok; tok = strtok_r(NULL, ",", &sv), i++)
        if (i == p->idx) {
            memset(b->nickname, 0, sizeof b->nickname);
            strncpy(b->nickname, tok, sizeof b->nickname); /* may fill all 32, like the real thing */
            return 0;
        }
    return 1;
}
static void accountProfileClose(AccountProfile *p) { (void)p; }

static char stub_open_dir[PATH_MAX];


/* ---- save enumeration: one entry per "<TID16>_<uid>" dir in SS_STUB_ARCHIVES,
 * plus decoys a correct implementation must ignore (BCAT, cache, system) ---- */
#include <dirent.h>
typedef struct {
    u64 save_data_id; u8 save_data_space_id; u8 save_data_type; u8 pad[6];
    AccountUid uid; u64 system_save_data_id; u64 application_id; u64 size;
    u16 index; u8 rank; u8 pad2[5];
} FsSaveDataInfo;
typedef struct { FsSaveDataInfo items[256]; int n, pos; } FsSaveDataInfoReader;

static void stub_add(FsSaveDataInfoReader *r, u8 type, u64 tid, u64 uid0) {
    FsSaveDataInfo *e;
    if (r->n >= 256) return;
    e = &r->items[r->n++];
    memset(e, 0, sizeof *e);
    e->save_data_type = type; e->application_id = tid; e->uid.uid[0] = uid0;
}
static Result fsOpenSaveDataInfoReader(FsSaveDataInfoReader *r, FsSaveDataSpaceId sp) {
    const char *root = getenv("SS_STUB_ARCHIVES");
    DIR *d;
    struct dirent *de;
    (void)sp;
    r->n = r->pos = 0;
    if (getenv("SS_STUB_SCANFAIL")) return 0x6A802; /* simulate a platform where enumeration is unsupported */
    if (!root || !(d = opendir(root))) return 1;
    while ((de = readdir(d))) {
        unsigned long long tid, uid;
        if (strlen(de->d_name) > 17 && de->d_name[16] == '_' &&
            sscanf(de->d_name, "%16llX_%llu", &tid, &uid) == 2)
            stub_add(r, FsSaveDataType_Account, tid, uid);
    }
    closedir(d);
    /* decoys, always present */
    stub_add(r, FsSaveDataType_Bcat, 0x0100DEC0DEC00000ULL, 1);
    stub_add(r, FsSaveDataType_Cache, 0x0100DEC1DEC00000ULL, 1);
    stub_add(r, FsSaveDataType_System, 0, 0);
    return 0;
}
static Result fsSaveDataInfoReaderRead(FsSaveDataInfoReader *r, FsSaveDataInfo *buf, s64 count, s64 *total) {
    s64 k = 0;
    while (k < count && r->pos < r->n) buf[k++] = r->items[r->pos++];
    *total = k;
    return 0;
}
static void fsSaveDataInfoReaderClose(FsSaveDataInfoReader *r) { (void)r; }

/* ---- installed-title names: SS_STUB_NAMES="0100AAAA00000000=Game A,..." ---- */
typedef struct { char name[0x200]; char author[0x100]; } NacpLanguageEntry;
typedef struct { NacpLanguageEntry lang[16]; u8 rest[0x3000]; } NacpStruct;
typedef struct { NacpStruct nacp; u8 icon[0x20000]; } NsApplicationControlData;
typedef enum { NsApplicationControlSource_Storage = 2 } NsApplicationControlSource;
static Result nsGetApplicationControlData(NsApplicationControlSource src, u64 tid,
                                          NsApplicationControlData *out, size_t size, u64 *actual) {
    const char *e = getenv("SS_STUB_NAMES");
    char want[32], *p;
    (void)src; (void)size;
    if (!e) return 0x1;
    snprintf(want, sizeof want, "%016llX=", (unsigned long long)tid);
    p = strstr(e, want);
    if (!p) return 0x1;
    p += strlen(want);
    memset(out, 0, sizeof out->nacp);
    {
        size_t n = strcspn(p, ",");
        if (n > 0x1FF) n = 0x1FF;
        memcpy(out->nacp.lang[2].name, p, n); /* not language 0: games fill whichever they support */
    }
    *actual = sizeof out->nacp;
    return 0;
}

static Result fsOpenSaveDataFileSystem(FsFileSystem *fs, FsSaveDataSpaceId sp, const FsSaveDataAttribute *a) {
    const char *root = getenv("SS_STUB_ARCHIVES");
    struct stat st;
    if (!root || sp != FsSaveDataSpaceId_User || a->save_data_type != FsSaveDataType_Account) return 0x202;
    snprintf(fs->dir, sizeof fs->dir, "%s/%016llX_%llu", root,
             (unsigned long long)a->application_id, (unsigned long long)a->uid.uid[0]);
    if (stat(fs->dir, &st) != 0 || !S_ISDIR(st.st_mode)) return 0x8207D402; /* "not found", with Atmosphere's extra high bits as seen on hardware */
    return 0;
}
static void fsFsClose(FsFileSystem *fs) { (void)fs; }

static int fsdevMountDevice(const char *name, FsFileSystem fs) {
    char link[64], real[PATH_MAX], cmd[3 * PATH_MAX + 64];
    struct stat st;
    snprintf(link, sizeof link, "%s:", name);
    if (lstat(link, &st) == 0) { fprintf(stderr, "STUB ERROR: '%s' mounted twice (leak)\n", link); return -1; }
    if (!realpath(fs.dir, real)) return -1;
    snprintf(cmd, sizeof cmd, "rm -rf '%s.snap' && cp -a '%s' '%s.snap'", real, real, real);
    if (system(cmd) != 0) return -1;
    strncpy(stub_open_dir, real, sizeof stub_open_dir - 1);
    return symlink(real, link);
}
static Result fsdevCommitDevice(const char *name) {
    char cmd[3 * PATH_MAX + 64], logp[PATH_MAX];
    FILE *f;
    (void)name;
    if (getenv("SS_STUB_FAIL_COMMIT")) return 0x1234;
    if (getenv("SS_STUB_JOURNAL")) { /* a commit holds only so many changed bytes */
        snprintf(cmd, sizeof cmd,
                 "cd '%s' && n=0; for f in $(find . -type f); do cmp -s \"$f\" '%s.snap'/\"$f\" || "
                 "n=$((n+$(wc -c <\"$f\"))); done; [ $n -le %ld ]",
                 stub_open_dir, stub_open_dir, atol(getenv("SS_STUB_JOURNAL")));
        if (system(cmd) != 0) return 0x2345;
    }
    snprintf(cmd, sizeof cmd, "rm -rf '%s.snap'", stub_open_dir);
    if (system(cmd) != 0) return 1;
    snprintf(cmd, sizeof cmd, "cp -a '%s' '%s.snap'", stub_open_dir, stub_open_dir); /* new baseline */
    if (system(cmd) != 0) return 1;
    snprintf(logp, sizeof logp, "%s/commits.log", getenv("SS_STUB_ARCHIVES"));
    f = fopen(logp, "a");
    if (f) { fprintf(f, "commit %s\n", stub_open_dir); fclose(f); }
    return 0;
}
static int fsdevUnmountDevice(const char *name) {
    char link[64], cmd[3 * PATH_MAX + 64];
    snprintf(link, sizeof link, "%s:", name);
    /* roll back to the last committed state, like a journaled save */
    snprintf(cmd, sizeof cmd, "rm -rf '%s' && mv '%s.snap' '%s'", stub_open_dir, stub_open_dir, stub_open_dir);
    if (system(cmd) != 0) fprintf(stderr, "STUB ERROR: rollback failed\n");
    return unlink(link);
}

#ifdef STUB_UI /* declarations only, to syntax-check main.c; never linked */
typedef struct { int dummy; } PadState;
typedef enum {
    HidNpadButton_A = 1, HidNpadButton_B = 2, HidNpadButton_X = 4, HidNpadButton_Y = 8,
    HidNpadButton_L = 16, HidNpadButton_R = 32, HidNpadButton_ZL = 64, HidNpadButton_ZR = 128,
    HidNpadButton_Plus = 256, HidNpadButton_Minus = 512,
    HidNpadButton_Up = 1024, HidNpadButton_Down = 2048, HidNpadButton_Left = 4096, HidNpadButton_Right = 8192,
    HidNpadButton_StickLUp = 16384, HidNpadButton_StickLDown = 32768,
    HidNpadButton_StickLLeft = 65536, HidNpadButton_StickLRight = 131072
} HidNpadButton;
#define HidNpadStyleSet_NpadStandard 1
typedef enum { NifmServiceType_User = 1 } NifmServiceType;
typedef enum { AccountServiceType_Application = 0, AccountServiceType_System = 1 } AccountServiceType;
typedef enum { NifmInternetConnectionType_WiFi } NifmInternetConnectionType;
typedef enum { NifmInternetConnectionStatus_Connected = 3 } NifmInternetConnectionStatus;
typedef struct { int dummy; } SwkbdConfig;
typedef enum { SwkbdType_Normal = 0, SwkbdType_NumPad = 1 } SwkbdType;
void consoleInit(void *); void consoleUpdate(void *); void consoleExit(void *); void consoleClear(void);
void padConfigureInput(int, int); void padInitializeDefault(PadState *); void padUpdate(PadState *);
u64 padGetButtonsDown(const PadState *); u64 padGetButtons(const PadState *); int appletMainLoop(void);
Result socketInitializeDefault(void); void socketExit(void);
Result nifmInitialize(NifmServiceType); void nifmExit(void);
Result nifmGetInternetConnectionStatus(NifmInternetConnectionType *, u32 *, NifmInternetConnectionStatus *);
Result accountInitialize(AccountServiceType); void accountExit(void);
Result nsInitialize(void); void nsExit(void);
Result swkbdCreate(SwkbdConfig *, s32);
void swkbdConfigMakePresetDefault(SwkbdConfig *);
void swkbdConfigSetType(SwkbdConfig *, SwkbdType);
void swkbdConfigSetHeaderText(SwkbdConfig *, const char *);
void swkbdConfigSetInitialText(SwkbdConfig *, const char *);
void swkbdConfigSetStringLenMax(SwkbdConfig *, u32);
Result swkbdShow(SwkbdConfig *, char *, size_t);
void swkbdClose(SwkbdConfig *);
u64 armGetSystemTick(void);
u64 armTicksToNs(u64);
#endif

#ifdef STUB_SYS /* declarations only, to syntax-check sysmain.c/log.c; never linked */
#define AppletType_None 0
#define Module_Libnx 345
#define LibnxError_InitFail_SM 1
#define LibnxError_InitFail_FS 2
#define MAKERESULT(m, d) ((Result)(((m) & 0x1FF) | (((d) & 0x1FFF) << 9)))
#define MAKEHOSVERSION(a, b, c) (((a) << 16) | ((b) << 8) | (c))
typedef struct { u8 major, minor, micro; u8 pad[0x20]; } SetSysFirmwareVersion;
typedef struct {
    u32 tcp_tx_buf_size, tcp_rx_buf_size, tcp_tx_buf_max_size, tcp_rx_buf_max_size;
    u32 udp_tx_buf_size, udp_rx_buf_size, num_bsd_sessions, sb_efficiency;
} SocketInitConfig;
Result smInitialize(void); void smExit(void);
Result setsysInitialize(void); void setsysExit(void);
Result setsysGetFirmwareVersion(SetSysFirmwareVersion *);
void hosversionSet(u32);
void diagAbortWithResult(Result) __attribute__((noreturn));
Result fsInitialize(void); void fsExit(void);
Result fsdevMountSdmc(void); Result fsdevUnmountAll(void);
Result pmdmntInitialize(void); void pmdmntExit(void);
Result pminfoInitialize(void); void pminfoExit(void);
Result pmdmntGetApplicationProcessId(u64 *);
Result pminfoGetProgramId(u64 *, u64);
const SocketInitConfig *socketGetDefaultInitConfig(void);
Result socketInitialize(const SocketInitConfig *);
void svcSleepThread(s64 ns);
u64 armGetSystemTick(void);
u64 armTicksToNs(u64);
#endif
#endif
