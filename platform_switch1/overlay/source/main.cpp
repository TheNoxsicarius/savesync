/*
 * SaveSync overlay for Ultrahand (Switch 1).
 *
 * A remote control for the background module: it starts and stops it, asks for a
 * pass (sync.request) and shows what the module wrote to status.ini and its log.
 * It never touches saves or the network itself.
 */
#define TESLA_INIT_IMPL
#include <tesla.hpp>

#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#define MODULE_ID 0x4200000000005353ULL
#define FLAGS_DIR "sdmc:/atmosphere/contents/4200000000005353/flags"
#define BOOT_FLAG FLAGS_DIR "/boot2.flag"
#define STATUS_PATH "sdmc:/config/savesync/status.ini"
#define REQUEST_PATH "sdmc:/config/savesync/sync.request"
#define LOG_PATH "sdmc:/switch/savesync/sysmodule.log"
#define LOG_LINES 5

static bool g_have_shell;

static bool exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}

static bool module_running() {
    u64 pid = 0;
    return R_SUCCEEDED(pmdmntGetProcessId(&pid, MODULE_ID)) && pid != 0;
}

static void module_set(bool on) {
    if (!g_have_shell || module_running() == on) return;
    if (on) {
        NcmProgramLocation location = {};
        u64 pid = 0;
        location.program_id = MODULE_ID;
        location.storageID = NcmStorageId_None;
        pmshellLaunchProgram(0, &location, &pid);
    } else {
        /* a save that is half written is not committed, and is redone next time */
        pmshellTerminateProgram(MODULE_ID);
    }
}

static void boot_set(bool on) {
    if (!on) {
        remove(BOOT_FLAG);
        return;
    }
    mkdir(FLAGS_DIR, 0777);
    FILE *f = fopen(BOOT_FLAG, "w");
    if (f) fclose(f);
}

/* "key=value" from status.ini, or fallback */
static std::string status_value(const char *key, const char *fallback) {
    std::string out = fallback;
    FILE *f = fopen(STATUS_PATH, "r");
    char line[192];
    size_t n = strlen(key);
    if (!f) return out;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strncmp(line, key, n) && line[n] == '=') out = line + n + 1;
    }
    fclose(f);
    return out;
}

/* the last lines of the log, reading only its tail */
static std::vector<std::string> log_tail() {
    std::vector<std::string> lines;
    FILE *f = fopen(LOG_PATH, "r");
    char line[256];
    if (!f) return lines;
    if (fseek(f, -2048, SEEK_END) == 0) {
        if (!fgets(line, sizeof line, f)) line[0] = 0; /* drop the cut-off first line */
    } else {
        rewind(f);
    }
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        lines.push_back(line);
        if (lines.size() > LOG_LINES) lines.erase(lines.begin());
    }
    fclose(f);
    return lines;
}

class MainGui : public tsl::Gui {
    tsl::elm::ListItem *state = nullptr, *last = nullptr, *sync = nullptr;
    tsl::elm::ToggleListItem *running = nullptr;
    std::vector<tsl::elm::ListItem *> log;
    int frame = 0;

    void refresh() {
        bool on = module_running();
        state->setValue(on ? status_value("state", "starting") : "off");
        last->setValue(status_value("last", "-"));
        if (running->getState() != on) running->setState(on); /* no needless animation */
        std::vector<std::string> lines = log_tail();
        for (size_t i = 0; i < log.size(); i++)
            log[i]->setText(i < lines.size() ? lines[i] : "");
    }

public:
    tsl::elm::Element *createUI() override {
        auto *frameElement = new tsl::elm::OverlayFrame("SaveSync", "background sync");
        auto *list = new tsl::elm::List();

        list->addItem(new tsl::elm::CategoryHeader("Status"));
        state = new tsl::elm::ListItem("State");
        last = new tsl::elm::ListItem("Last");
        list->addItem(state);
        list->addItem(last);

        list->addItem(new tsl::elm::CategoryHeader("Controls"));
        sync = new tsl::elm::ListItem("Sync Now");
        sync->setClickListener([this](u64 keys) {
            if (!(keys & HidNpadButton_A)) return false;
            if (!module_running()) {
                sync->setValue("turn sync on first");
                return true;
            }
            FILE *f = fopen(REQUEST_PATH, "w");
            if (f) fclose(f);
            sync->setValue(f ? "requested" : "failed");
            return true;
        });
        list->addItem(sync);

        running = new tsl::elm::ToggleListItem("Background Sync", module_running());
        running->setStateChangedListener([](bool on) { module_set(on); });
        list->addItem(running);

        auto *boot = new tsl::elm::ToggleListItem("Start At Boot", exists(BOOT_FLAG));
        boot->setStateChangedListener([](bool on) { boot_set(on); });
        list->addItem(boot);

        list->addItem(new tsl::elm::CategoryHeader("Recent Log"));
        for (int i = 0; i < LOG_LINES; i++) {
            auto *item = new tsl::elm::ListItem("", "", true);
            log.push_back(item);
            list->addItem(item);
        }

        refresh();
        frameElement->setContent(list);
        return frameElement;
    }

    /* called every frame; the files are read about once a second */
    void update() override {
        if (++frame >= 60) {
            frame = 0;
            refresh();
        }
    }
};

class SaveSyncOverlay : public tsl::Overlay {
public:
    void initServices() override { g_have_shell = R_SUCCEEDED(pmshellInitialize()); }
    void exitServices() override {
        if (g_have_shell) pmshellExit();
    }
    std::unique_ptr<tsl::Gui> loadInitialGui() override { return initially<MainGui>(); }
};

int main(int argc, char **argv) { return tsl::loop<SaveSyncOverlay>(argc, argv); }
