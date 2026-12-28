#define _GNU_SOURCE
#include "sys_bridge.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <arpa/inet.h>
#include <time.h>
#include <unistd.h>
#include <dbus/dbus.h>

static void gs_to_cstr(gs_str_t s, char *buf, size_t cap) {
    size_t n = (size_t)s.len < cap - 1 ? (size_t)s.len : cap - 1;
    if (n > 0 && s.data) memcpy(buf, s.data, n);
    buf[n] = '\0';
}

/* ---- Time & Calendar ---- */
void sys_get_time(sys_time_t *t) {
    time_t now = time(NULL);
    struct tm lt;
    localtime_r(&now, &lt);
    t->year = lt.tm_year + 1900;
    t->month = lt.tm_mon + 1;
    t->day = lt.tm_mday;
    t->wday = lt.tm_wday;
    t->hour = lt.tm_hour;
    t->min = lt.tm_min;
    t->sec = lt.tm_sec;
}

int32_t sys_days_in_month(int32_t year, int32_t month) {
    static const int d[12] = { 31,28,31,30,31,30,31,31,30,31,30,31 };
    if (month < 1 || month > 12) return 30;
    if (month == 2 && ((year % 4 == 0 && year % 100 != 0) || (year % 400 == 0))) return 29;
    return d[month - 1];
}

int32_t sys_first_wday(int32_t year, int32_t month) {
    struct tm tm = {0};
    tm.tm_year = year - 1900;
    tm.tm_mon = month - 1;
    tm.tm_mday = 1;
    mktime(&tm);
    return (tm.tm_wday + 6) % 7; /* 0=Mon..6=Sun */
}

/* ---- /proc/meminfo ---- */
void sys_mem_info(sys_mem_t *m) {
    memset(m, 0, sizeof(*m));
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) return;
    char line[128];
    int64_t swap_free = 0;
    while (fgets(line, sizeof(line), f)) {
        long long v = 0;
        if (sscanf(line, "MemTotal: %lld kB", &v) == 1) m->total_kb = v;
        else if (sscanf(line, "MemAvailable: %lld kB", &v) == 1) m->avail_kb = v;
        else if (sscanf(line, "SwapTotal: %lld kB", &v) == 1) m->swap_total_kb = v;
        else if (sscanf(line, "SwapFree: %lld kB", &v) == 1) swap_free = v;
    }
    fclose(f);
    m->used_kb = m->total_kb > m->avail_kb ? m->total_kb - m->avail_kb : 0;
    m->swap_used_kb = m->swap_total_kb > swap_free ? m->swap_total_kb - swap_free : 0;
    if (m->total_kb > 0) m->used_pct = (int32_t)((m->used_kb * 100) / m->total_kb);
}

/* ---- statvfs free disk space ---- */
int64_t sys_disk_avail_kb(gs_str_t path) {
    char buf[256];
    gs_to_cstr(path, buf, sizeof(buf));
    struct statvfs vfs;
    if (statvfs(buf, &vfs) != 0) return -1;
    return (int64_t)vfs.f_bavail * (int64_t)(vfs.f_frsize ? vfs.f_frsize : vfs.f_bsize) / 1024;
}

/* ---- /proc/stat CPU ---- */
static uint64_t g_prev_tot[33], g_prev_idle[33];
static bool g_cpu_init = false;

void sys_cpu_sample(sys_cpu_t *c) {
    memset(c, 0, sizeof(*c));
    FILE *f = fopen("/proc/stat", "r");
    if (!f) return;
    char line[256];
    int core = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "cpu", 3) != 0) break;
        unsigned long long u=0, n=0, s=0, id=0, io=0, irq=0, sirq=0, st=0;
        if (line[3] == ' ') {
            sscanf(line + 4, "%llu %llu %llu %llu %llu %llu %llu %llu", &u,&n,&s,&id,&io,&irq,&sirq,&st);
            uint64_t tot = u+n+s+id+io+irq+sirq+st;
            uint64_t idl = id+io;
            if (g_cpu_init && tot > g_prev_tot[0]) {
                uint64_t dt = tot - g_prev_tot[0];
                uint64_t di = idl - g_prev_idle[0];
                c->total_pct = (int32_t)(((dt - di) * 100) / dt);
            }
            g_prev_tot[0] = tot; g_prev_idle[0] = idl;
        } else if (isdigit((unsigned char)line[3]) && core < 32) {
            char *sp = strchr(line, ' ');
            if (sp) {
                sscanf(sp + 1, "%llu %llu %llu %llu %llu %llu %llu %llu", &u,&n,&s,&id,&io,&irq,&sirq,&st);
                uint64_t tot = u+n+s+id+io+irq+sirq+st;
                uint64_t idl = id+io;
                if (g_cpu_init && tot > g_prev_tot[core + 1]) {
                    uint64_t dt = tot - g_prev_tot[core + 1];
                    uint64_t di = idl - g_prev_idle[core + 1];
                    c->core_pct[core] = (int32_t)(((dt - di) * 100) / dt);
                }
                g_prev_tot[core + 1] = tot; g_prev_idle[core + 1] = idl;
                core++;
            }
        }
    }
    fclose(f);
    c->core_count = core;
    g_cpu_init = true;
}

/* ---- /proc/diskstats & /proc/net/dev ---- */
static uint64_t g_prev_dr = 0, g_prev_dw = 0, g_prev_nr = 0, g_prev_nt = 0;
static struct timespec g_prev_io_ts = {0};
static bool g_io_init = false;

void sys_io_sample(sys_io_t *io) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    uint64_t dr = 0, dw = 0, nr = 0, nt = 0;

    FILE *f = fopen("/proc/diskstats", "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            int maj, min; char name[64];
            unsigned long long r1,r2,rsec,r4,w1,w2,wsec;
            if (sscanf(line, "%d %d %63s %llu %llu %llu %llu %llu %llu %llu",
                       &maj, &min, name, &r1, &r2, &rsec, &r4, &w1, &w2, &wsec) == 10) {
                /* whole disks only: nvme*n* (no 'p'), sd[a-z], vd[a-z] */
                bool whole = false;
                if (strncmp(name, "nvme", 4) == 0 && strchr(name, 'p') == NULL) whole = true;
                else if ((name[0] == 's' || name[0] == 'v') && name[1] == 'd' && name[2] && !isdigit((unsigned char)name[3]) && name[3] == '\0') whole = true;
                if (whole) { dr += rsec; dw += wsec; }
            }
        }
        fclose(f);
    }

    f = fopen("/proc/net/dev", "r");
    if (f) {
        char line[256];
        fgets(line, sizeof(line), f);
        fgets(line, sizeof(line), f);
        while (fgets(line, sizeof(line), f)) {
            char *colon = strchr(line, ':');
            if (!colon) continue;
            *colon = '\0';
            char *iface = line;
            while (*iface == ' ') iface++;
            if (strcmp(iface, "lo") == 0) continue;
            unsigned long long rb, rp, re, rd, rf, rfr, rc, rm, tb;
            if (sscanf(colon + 1, "%llu %llu %llu %llu %llu %llu %llu %llu %llu",
                       &rb,&rp,&re,&rd,&rf,&rfr,&rc,&rm,&tb) == 9) {
                nr += rb; nt += tb;
            }
        }
        fclose(f);
    }

    if (!g_io_init) {
        memset(io, 0, sizeof(*io));
        g_prev_dr = dr; g_prev_dw = dw; g_prev_nr = nr; g_prev_nt = nt;
        g_prev_io_ts = now;
        g_io_init = true;
        return;
    }
    double dt = (now.tv_sec - g_prev_io_ts.tv_sec) + (now.tv_nsec - g_prev_io_ts.tv_nsec) / 1e9;
    if (dt <= 0.05) {
        /* Too soon: keep the previous rates in *io and the previous
         * baseline untouched. Updating the baseline here would make a
         * burst of sub-50ms calls permanently clobber computed rates
         * with zeros (mini refreshes on poll returns). */
        return;
    }
    io->disk_read_kbs = ((double)(dr - g_prev_dr) * 0.5) / dt;
    io->disk_write_kbs = ((double)(dw - g_prev_dw) * 0.5) / dt;
    io->net_rx_kbs = ((double)(nr - g_prev_nr) / 1024.0) / dt;
    io->net_tx_kbs = ((double)(nt - g_prev_nt) / 1024.0) / dt;
    g_prev_dr = dr; g_prev_dw = dw; g_prev_nr = nr; g_prev_nt = nt;
    g_prev_io_ts = now;
}

/* ---- /sys/class/power_supply ---- */
void sys_battery_info(sys_bat_t *b) {
    memset(b, 0, sizeof(*b));
    DIR *d = opendir("/sys/class/power_supply");
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        char path[256], buf[64];
        snprintf(path, sizeof(path), "/sys/class/power_supply/%s/type", de->d_name);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        bool is_bat = (fgets(buf, sizeof(buf), f) && strncmp(buf, "Battery", 7) == 0);
        fclose(f);
        if (!is_bat) continue;
        b->present = true;
        snprintf(path, sizeof(path), "/sys/class/power_supply/%s/capacity", de->d_name);
        if ((f = fopen(path, "r"))) { if (fgets(buf, sizeof(buf), f)) b->pct = atoi(buf); fclose(f); }
        snprintf(path, sizeof(path), "/sys/class/power_supply/%s/status", de->d_name);
        if ((f = fopen(path, "r"))) {
            if (fgets(buf, sizeof(buf), f)) b->charging = (strncmp(buf, "Charging", 8) == 0 || strncmp(buf, "Full", 4) == 0);
            fclose(f);
        }
        snprintf(path, sizeof(path), "/sys/class/power_supply/%s/power_now", de->d_name);
        if ((f = fopen(path, "r"))) {
            if (fgets(buf, sizeof(buf), f)) b->power_mw = (int32_t)(atoll(buf) / 1000);
            fclose(f);
        }
        break;
    }
    closedir(d);
}

/* ---- Processes (/proc/<pid>) ---- */
#define MAX_PROCS 512
typedef struct {
    int32_t pid;
    char name[64];
    int32_t cpu_tenths;
    int64_t mem_kb;
    int32_t state;
    uint64_t ticks;
} proc_entry_t;

static proc_entry_t g_procs[MAX_PROCS];
static int g_proc_count = 0;
static struct { int32_t pid; uint64_t ticks; } g_prev_procs[MAX_PROCS];
static int g_prev_proc_count = 0;
static struct timespec g_prev_proc_ts = {0};
static bool g_proc_init = false;

void sys_proc_refresh(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    double dt = g_proc_init ? ((now.tv_sec - g_prev_proc_ts.tv_sec) + (now.tv_nsec - g_prev_proc_ts.tv_nsec) / 1e9) : 1.0;
    if (dt < 0.05) dt = 0.05;
    long hz = sysconf(_SC_CLK_TCK);
    long page_kb = sysconf(_SC_PAGESIZE) / 1024;
    if (hz <= 0) hz = 100;

    DIR *d = opendir("/proc");
    if (!d) return;
    int count = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && count < MAX_PROCS) {
        if (!isdigit((unsigned char)de->d_name[0])) continue;
        int32_t pid = atoi(de->d_name);
        char path[128], buf[512];
        snprintf(path, sizeof(path), "/proc/%d/stat", pid);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        size_t n = fread(buf, 1, sizeof(buf) - 1, f);
        fclose(f);
        buf[n] = '\0';
        char *lp = strchr(buf, '(');
        char *rp = strrchr(buf, ')');
        if (!lp || !rp || rp <= lp) continue;
        proc_entry_t *pe = &g_procs[count];
        pe->pid = pid;
        size_t nl = (size_t)(rp - lp - 1);
        if (nl >= sizeof(pe->name)) nl = sizeof(pe->name) - 1;
        memcpy(pe->name, lp + 1, nl);
        pe->name[nl] = '\0';

        char st = 'S';
        unsigned long long utime = 0, stime = 0;
        long rss = 0;
        /* fields after ') ': 3=state, 14=utime, 15=stime, 24=rss */
        char *p = rp + 2;
        if (*p) st = *p;
        int field = 3;
        while (*p && field < 24) {
            if (*p == ' ') {
                field++;
                if (field == 14) utime = strtoull(p + 1, NULL, 10);
                else if (field == 15) stime = strtoull(p + 1, NULL, 10);
                else if (field == 24) rss = strtol(p + 1, NULL, 10);
            }
            p++;
        }
        pe->state = (int32_t)st;
        pe->mem_kb = (int64_t)rss * page_kb;
        pe->ticks = utime + stime;
        pe->cpu_tenths = 0;

        if (g_proc_init) {
            for (int j = 0; j < g_prev_proc_count; j++) {
                if (g_prev_procs[j].pid == pid) {
                    if (pe->ticks >= g_prev_procs[j].ticks) {
                        double pct = ((double)(pe->ticks - g_prev_procs[j].ticks) / (double)hz) / dt * 100.0;
                        pe->cpu_tenths = (int32_t)round(pct * 10.0);
                    }
                    break;
                }
            }
        }
        count++;
    }
    closedir(d);

    g_proc_count = count;
    g_prev_proc_count = count;
    for (int i = 0; i < count; i++) {
        g_prev_procs[i].pid = g_procs[i].pid;
        g_prev_procs[i].ticks = g_procs[i].ticks;
    }
    g_prev_proc_ts = now;
    g_proc_init = true;
}

int32_t sys_proc_count(void) { return g_proc_count; }
int32_t sys_proc_pid(int32_t i) { return (i >= 0 && i < g_proc_count) ? g_procs[i].pid : 0; }
uint64_t sys_proc_name(int32_t i) { return (i >= 0 && i < g_proc_count) ? (uint64_t)(uintptr_t)g_procs[i].name : 0; }
int32_t sys_proc_cpu_tenths(int32_t i) { return (i >= 0 && i < g_proc_count) ? g_procs[i].cpu_tenths : 0; }
int64_t sys_proc_mem_kb(int32_t i) { return (i >= 0 && i < g_proc_count) ? g_procs[i].mem_kb : 0; }
int32_t sys_proc_state(int32_t i) { return (i >= 0 && i < g_proc_count) ? g_procs[i].state : 0; }
bool sys_proc_kill(int32_t pid, int32_t sig) { return (pid > 1) && (kill(pid, sig) == 0); }

/* ---- Process Spawning (double-fork, no zombies) ---- */
static void spawn_sh(const char *cmd) {
    pid_t p = fork();
    if (p == 0) {
        setsid();
        if (fork() == 0) {
            int dn = open("/dev/null", O_RDWR);
            if (dn >= 0) { dup2(dn, 0); dup2(dn, 1); dup2(dn, 2); close(dn); }
            execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
            _exit(127);
        }
        _exit(0);
    } else if (p > 0) {
        waitpid(p, NULL, 0);
    }
}

void sys_spawn_cmd(gs_str_t cmd) {
    char buf[512];
    gs_to_cstr(cmd, buf, sizeof(buf));
    if (buf[0]) spawn_sh(buf);
}

void sys_spawn_self(gs_str_t arg) {
    char exe[256], abuf[64];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0) return;
    exe[n] = '\0';
    gs_to_cstr(arg, abuf, sizeof(abuf));
    pid_t p = fork();
    if (p == 0) {
        setsid();
        if (fork() == 0) {
            int dn = open("/dev/null", O_RDWR);
            if (dn >= 0) { dup2(dn, 0); dup2(dn, 1); dup2(dn, 2); close(dn); }
            execl(exe, exe, abuf, (char *)NULL);
            _exit(127);
        }
        _exit(0);
    } else if (p > 0) {
        waitpid(p, NULL, 0);
    }
}

/* ---- Desktop App Launcher ---- */
#define MAX_APPS 256
typedef struct {
    char name[96];
    char comment[128];
    char exec[256];
    char icon[96];
    bool terminal;
} app_entry_t;

static app_entry_t *g_apps = NULL;
static int g_app_count = 0;

static int cmp_apps(const void *a, const void *b) {
    return strcasecmp(((const app_entry_t *)a)->name, ((const app_entry_t *)b)->name);
}

static void scan_desktop_dir(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && g_app_count < MAX_APPS) {
        size_t len = strlen(de->d_name);
        if (len < 9 || strcmp(de->d_name + len - 8, ".desktop") != 0) continue;
        char path[512];
        snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        bool in_entry = false, no_disp = false, is_app = false, term = false;
        char name[96] = "", comment[128] = "", exec_cmd[256] = "", icon_name[96] = "";
        char line[512];
        while (fgets(line, sizeof(line), f)) {
            char *nl = strpbrk(line, "\r\n");
            if (nl) *nl = '\0';
            if (line[0] == '[') {
                in_entry = (strcmp(line, "[Desktop Entry]") == 0);
                continue;
            }
            if (!in_entry) continue;
            if (strcmp(line, "Type=Application") == 0) is_app = true;
            else if (strcmp(line, "NoDisplay=true") == 0 || strcmp(line, "Hidden=true") == 0) no_disp = true;
            else if (strcmp(line, "Terminal=true") == 0) term = true;
            else if (strncmp(line, "Name=", 5) == 0 && !name[0]) snprintf(name, sizeof(name), "%s", line + 5);
            else if (strncmp(line, "Comment=", 8) == 0 && !comment[0]) snprintf(comment, sizeof(comment), "%s", line + 8);
            else if (strncmp(line, "Exec=", 5) == 0 && !exec_cmd[0]) snprintf(exec_cmd, sizeof(exec_cmd), "%s", line + 5);
            else if (strncmp(line, "Icon=", 5) == 0 && !icon_name[0]) snprintf(icon_name, sizeof(icon_name), "%s", line + 5);
        }
        fclose(f);
        if (is_app && !no_disp && name[0] && exec_cmd[0]) {
            bool dup = false;
            for (int i = 0; i < g_app_count; i++) {
                if (strcmp(g_apps[i].name, name) == 0) { dup = true; break; }
            }
            if (!dup) {
                app_entry_t *ae = &g_apps[g_app_count++];
                snprintf(ae->name, sizeof(ae->name), "%s", name);
                snprintf(ae->comment, sizeof(ae->comment), "%s", comment);
                snprintf(ae->exec, sizeof(ae->exec), "%s", exec_cmd);
                snprintf(ae->icon, sizeof(ae->icon), "%s", icon_name);
                ae->terminal = term;
            }
        }
    }
    closedir(d);
}

void sys_app_scan(void) {
    if (!g_apps) g_apps = calloc(MAX_APPS, sizeof(app_entry_t));
    if (!g_apps) return;
    g_app_count = 0;
    const char *home = getenv("HOME");
    if (home) {
        char local[256];
        snprintf(local, sizeof(local), "%s/.local/share/applications", home);
        scan_desktop_dir(local);
    }
    scan_desktop_dir("/usr/local/share/applications");
    scan_desktop_dir("/usr/share/applications");
    if (g_app_count > 1) qsort(g_apps, (size_t)g_app_count, sizeof(app_entry_t), cmp_apps);
}

void sys_app_clear(void) {
    free(g_apps);
    g_apps = NULL;
    g_app_count = 0;
}

int32_t sys_app_count(void) { return g_app_count; }
uint64_t sys_app_name(int32_t i) { return (g_apps && i >= 0 && i < g_app_count) ? (uint64_t)(uintptr_t)g_apps[i].name : 0; }
uint64_t sys_app_comment(int32_t i) { return (g_apps && i >= 0 && i < g_app_count) ? (uint64_t)(uintptr_t)g_apps[i].comment : 0; }
int32_t sys_app_icon(int32_t i) {
    if (!g_apps || i < 0 || i >= g_app_count || !g_apps[i].icon[0]) return -1;
    return wl_icon_load_cstr(g_apps[i].icon);
}

/* Cached app_id -> icon_id lookup for taskbar windows */
#define MAX_APPID_MAP 64
static struct { bool used; char app_id[96]; int32_t icon_id; } g_appid_map[MAX_APPID_MAP];

static bool find_desktop_icon_in_dir(const char *dir, const char *app_id, char *out_icon, size_t cap) {
    char path[384];
    /* Fast path: <app_id>.desktop */
    snprintf(path, sizeof(path), "%s/%s.desktop", dir, app_id);
    FILE *f = fopen(path, "r");
    if (!f) {
        /* Try lowercase */
        char low[96];
        size_t n = strlen(app_id); if (n >= sizeof(low)) n = sizeof(low) - 1;
        for (size_t i = 0; i < n; i++) low[i] = (char)tolower((unsigned char)app_id[i]);
        low[n] = '\0';
        snprintf(path, sizeof(path), "%s/%s.desktop", dir, low);
        f = fopen(path, "r");
    }
    if (!f) return false;
    bool in_entry = false;
    char line[256];
    bool found = false;
    while (fgets(line, sizeof(line), f)) {
        char *nl = strpbrk(line, "\r\n"); if (nl) *nl = '\0';
        if (line[0] == '[') { in_entry = (strcmp(line, "[Desktop Entry]") == 0); continue; }
        if (in_entry && strncmp(line, "Icon=", 5) == 0 && line[5]) {
            snprintf(out_icon, cap, "%s", line + 5);
            found = true;
            break;
        }
    }
    fclose(f);
    return found;
}

int32_t sys_icon_for_app_id(gs_str_t app_id) {
    if (!app_id.data || app_id.len <= 0) return -1;
    char buf[96];
    gs_to_cstr(app_id, buf, sizeof(buf));
    if (!buf[0]) return -1;
    int free_slot = -1;
    for (int i = 0; i < MAX_APPID_MAP; i++) {
        if (g_appid_map[i].used) {
            if (strcmp(g_appid_map[i].app_id, buf) == 0) return g_appid_map[i].icon_id;
        } else if (free_slot < 0) free_slot = i;
    }
    int32_t id = wl_icon_load_cstr(buf);
    if (id < 0) {
        char icon_name[96] = "";
        const char *home = getenv("HOME");
        bool ok = false;
        if (home) {
            char local[256];
            snprintf(local, sizeof(local), "%s/.local/share/applications", home);
            ok = find_desktop_icon_in_dir(local, buf, icon_name, sizeof(icon_name));
        }
        if (!ok) ok = find_desktop_icon_in_dir("/usr/share/applications", buf, icon_name, sizeof(icon_name));
        if (ok && icon_name[0]) id = wl_icon_load_cstr(icon_name);
    }
    if (free_slot >= 0) {
        g_appid_map[free_slot].used = true;
        snprintf(g_appid_map[free_slot].app_id, sizeof(g_appid_map[free_slot].app_id), "%s", buf);
        g_appid_map[free_slot].icon_id = id;
    }
    return id;
}

void sys_app_launch(int32_t i) {
    if (!g_apps || i < 0 || i >= g_app_count) return;
    char cleaned[300];
    int o = 0;
    const char *s = g_apps[i].exec;
    while (*s && o < 280) {
        if (*s == '%' && s[1]) { s += 2; continue; }
        cleaned[o++] = *s++;
    }
    cleaned[o] = '\0';
    if (g_apps[i].terminal) {
        char cmd[340];
        snprintf(cmd, sizeof(cmd), "foot -e %s", cleaned);
        spawn_sh(cmd);
    } else {
        spawn_sh(cleaned);
    }
}

/* ---- Audio (PipeWire / WirePlumber via wpctl on-demand) ---- */
#define MAX_AUDIO_DEVS 16
typedef struct {
    int32_t id;
    char name[96];
    bool is_default;
} audio_dev_t;

static audio_dev_t g_sinks[MAX_AUDIO_DEVS];
static int g_sink_count = 0;
static audio_dev_t g_sources[MAX_AUDIO_DEVS];
static int g_source_count = 0;
static int32_t g_sink_vol = 50;
static bool g_sink_muted = false;
static int32_t g_source_vol = 100;
static bool g_source_muted = false;

static void parse_wpctl_vol(const char *target, int32_t *vol_out, bool *mute_out) {
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "wpctl get-volume %s 2>/dev/null", target);
    FILE *f = popen(cmd, "r");
    if (!f) return;
    char line[128];
    if (fgets(line, sizeof(line), f)) {
        double v = 0.0;
        if (sscanf(line, "Volume: %lf", &v) == 1) {
            *vol_out = (int32_t)round(v * 100.0);
        }
        *mute_out = (strstr(line, "MUTED") != NULL);
    }
    pclose(f);
}

void sys_audio_refresh(void) {
    parse_wpctl_vol("@DEFAULT_AUDIO_SINK@", &g_sink_vol, &g_sink_muted);
    parse_wpctl_vol("@DEFAULT_AUDIO_SOURCE@", &g_source_vol, &g_source_muted);
    g_sink_count = 0;
    g_source_count = 0;
    FILE *f = popen("wpctl status 2>/dev/null", "r");
    if (!f) return;
    char line[256];
    int section = 0; /* 1=audio, 2=sinks, 3=sources */
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "Audio", 5) == 0) { section = 1; continue; }
        if (strncmp(line, "Video", 5) == 0 || strncmp(line, "Settings", 8) == 0) { section = 0; continue; }
        if (section == 0) continue;
        if (strstr(line, "Sinks:")) { section = 2; continue; }
        if (strstr(line, "Sources:")) { section = 3; continue; }
        if (strstr(line, "Filters:") || strstr(line, "Streams:") || strstr(line, "Devices:")) { section = 1; continue; }
        if (section == 2 || section == 3) {
            char *p = line;
            bool is_def = false;
            while (*p && !isdigit((unsigned char)*p)) {
                if (*p == '*') is_def = true;
                p++;
            }
            if (!isdigit((unsigned char)*p)) continue;
            int id = atoi(p);
            char *dot = strchr(p, '.');
            if (!dot) continue;
            dot++;
            while (*dot == ' ') dot++;
            char *br = strstr(dot, "[vol:");
            if (br) *br = '\0';
            char *nl = strpbrk(dot, "\r\n");
            if (nl) *nl = '\0';
            size_t len = strlen(dot);
            while (len > 0 && dot[len - 1] == ' ') dot[--len] = '\0';
            if (section == 2 && g_sink_count < MAX_AUDIO_DEVS) {
                g_sinks[g_sink_count].id = id;
                snprintf(g_sinks[g_sink_count].name, 96, "%s", dot);
                g_sinks[g_sink_count].is_default = is_def;
                g_sink_count++;
            } else if (section == 3 && g_source_count < MAX_AUDIO_DEVS) {
                g_sources[g_source_count].id = id;
                snprintf(g_sources[g_source_count].name, 96, "%s", dot);
                g_sources[g_source_count].is_default = is_def;
                g_source_count++;
            }
        }
    }
    pclose(f);
}

int32_t sys_audio_sink_vol(void) { return g_sink_vol; }

/* ---- Zero-subprocess PulseAudio native socket audio monitor ---- */
enum {
    PA_CMD_REPLY = 2,
    PA_CMD_AUTH = 8,
    PA_CMD_SET_CLIENT_NAME = 9,
    PA_CMD_SUBSCRIBE = 35,
    PA_CMD_SUBSCRIBE_EVENT = 66,
    PA_CMD_GET_SINK_INFO = 21,
    PA_CMD_GET_SERVER_INFO = 20,
};
enum {
    PA_TAG_STRING = 't', PA_TAG_STRING_NULL = 'N', PA_TAG_U32 = 'L',
    PA_TAG_U8 = 'B', PA_TAG_U64 = 'R', PA_TAG_SAMPLE_SPEC = 'a',
    PA_TAG_ARBITRARY = 'x', PA_TAG_BOOL_TRUE = '1', PA_TAG_BOOL_FALSE = '0',
    PA_TAG_TIMEVAL = 'T', PA_TAG_USEC = 'U', PA_TAG_CHANNEL_MAP = 'm',
    PA_TAG_CVOLUME = 'v', PA_TAG_PROPLIST = 'P', PA_TAG_VOLUME = 'V',
};

static int g_pa_fd = -1;
static char g_pa_def_sink[256] = {0};
static uint8_t g_pa_rx[16384];
static size_t g_pa_rx_len = 0;

static size_t pa_put_u32(uint8_t *b, uint32_t v) {
    b[0] = PA_TAG_U32;
    uint32_t n = htonl(v);
    memcpy(b + 1, &n, 4);
    return 5;
}
static size_t pa_put_str(uint8_t *b, const char *s) {
    b[0] = PA_TAG_STRING;
    size_t l = strlen(s) + 1;
    memcpy(b + 1, s, l);
    return 1 + l;
}
static size_t pa_put_arb(uint8_t *b, const void *d, uint32_t len) {
    b[0] = PA_TAG_ARBITRARY;
    uint32_t n = htonl(len);
    memcpy(b + 1, &n, 4);
    if (len) memcpy(b + 5, d, len);
    return 5 + len;
}
static bool pa_send(int fd, const uint8_t *payload, uint32_t len) {
    uint32_t hdr[5] = { htonl(len), htonl(0xffffffffu), 0, 0, 0 };
    return write(fd, hdr, 20) == 20 && write(fd, payload, len) == (ssize_t)len;
}
static bool pa_read_exact(int fd, void *buf, size_t n) {
    size_t got = 0;
    while (got < n) {
        ssize_t r = read(fd, (uint8_t *)buf + got, n - got);
        if (r <= 0) return false;
        got += (size_t)r;
    }
    return true;
}
static bool pa_read_u32(const uint8_t **p, const uint8_t *end, uint32_t *out) {
    if (*p + 5 > end || **p != PA_TAG_U32) return false;
    uint32_t n; memcpy(&n, *p + 1, 4); *out = ntohl(n); *p += 5; return true;
}
static bool pa_read_str(const uint8_t **p, const uint8_t *end, const char **out) {
    if (*p >= end) return false;
    if (**p == PA_TAG_STRING_NULL) { *out = ""; (*p)++; return true; }
    if (**p != PA_TAG_STRING) return false;
    (*p)++;
    const uint8_t *z = memchr(*p, 0, (size_t)(end - *p));
    if (!z) return false;
    *out = (const char *)*p;
    *p = z + 1;
    return true;
}
static bool pa_skip(const uint8_t **p, const uint8_t *end) {
    if (*p >= end) return false;
    uint8_t t = *(*p)++;
    switch (t) {
        case PA_TAG_STRING: { const uint8_t *z = memchr(*p, 0, (size_t)(end - *p)); if (!z) return false; *p = z + 1; return true; }
        case PA_TAG_STRING_NULL: case PA_TAG_BOOL_TRUE: case PA_TAG_BOOL_FALSE: return true;
        case PA_TAG_U8: if (*p + 1 > end) return false; *p += 1; return true;
        case PA_TAG_U32: case PA_TAG_VOLUME: if (*p + 4 > end) return false; *p += 4; return true;
        case PA_TAG_U64: case PA_TAG_USEC: case PA_TAG_TIMEVAL: if (*p + 8 > end) return false; *p += 8; return true;
        case PA_TAG_SAMPLE_SPEC: if (*p + 6 > end) return false; *p += 6; return true;
        case PA_TAG_ARBITRARY: { if (*p + 4 > end) return false; uint32_t n; memcpy(&n, *p, 4); n = ntohl(n); *p += 4; if (*p + n > end) return false; *p += n; return true; }
        case PA_TAG_CHANNEL_MAP: { if (*p + 1 > end) return false; uint8_t c = *(*p)++; if (*p + c > end) return false; *p += c; return true; }
        case PA_TAG_CVOLUME: { if (*p + 1 > end) return false; uint8_t c = *(*p)++; if (*p + 4 * c > end) return false; *p += 4 * c; return true; }
        case PA_TAG_PROPLIST: {
            while (*p < end) {
                if (**p == PA_TAG_STRING_NULL) { (*p)++; return true; }
                if (!pa_skip(p, end) || !pa_skip(p, end) || !pa_skip(p, end)) return false;
            }
            return false;
        }
        default: return false;
    }
}
static void pa_req_server_info(int fd) {
    uint8_t buf[32]; size_t off = 0;
    off += pa_put_u32(buf + off, PA_CMD_GET_SERVER_INFO);
    off += pa_put_u32(buf + off, 3);
    pa_send(fd, buf, (uint32_t)off);
}
static void pa_req_sink_info(int fd, const char *name) {
    if (!name || !name[0]) return;
    uint8_t buf[320]; size_t off = 0;
    off += pa_put_u32(buf + off, PA_CMD_GET_SINK_INFO);
    off += pa_put_u32(buf + off, 4);
    off += pa_put_u32(buf + off, 0xffffffffu);
    off += pa_put_str(buf + off, name);
    pa_send(fd, buf, (uint32_t)off);
}
static bool pa_handle_packet(const uint8_t *pkt, size_t len) {
    const uint8_t *p = pkt, *end = pkt + len;
    uint32_t cmd = 0, tag = 0;
    if (!pa_read_u32(&p, end, &cmd) || !pa_read_u32(&p, end, &tag)) return false;
    if (cmd == PA_CMD_SUBSCRIBE_EVENT) {
        uint32_t ev_type = 0;
        if (!pa_read_u32(&p, end, &ev_type)) return false;
        uint32_t facility = ev_type & 0x0fu;
        if (facility == 7) pa_req_server_info(g_pa_fd);
        else if (facility == 0 && g_pa_def_sink[0]) pa_req_sink_info(g_pa_fd, g_pa_def_sink);
        return false;
    }
    if (cmd != PA_CMD_REPLY) return false;
    if (tag == 3) {
        const char *sink = "";
        if (!pa_skip(&p, end) || !pa_skip(&p, end) || !pa_skip(&p, end) ||
            !pa_skip(&p, end) || !pa_skip(&p, end) || !pa_read_str(&p, end, &sink)) return false;
        if (sink[0]) {
            snprintf(g_pa_def_sink, sizeof(g_pa_def_sink), "%s", sink);
            pa_req_sink_info(g_pa_fd, g_pa_def_sink);
        }
        return false;
    }
    if (tag == 4) {
        if (!pa_skip(&p, end) || !pa_skip(&p, end) || !pa_skip(&p, end) ||
            !pa_skip(&p, end) || !pa_skip(&p, end) || !pa_skip(&p, end)) return false;
        if (p >= end || *p != PA_TAG_CVOLUME) return false;
        p++;
        if (p >= end) return false;
        uint8_t ch = *p++;
        if (p + 4 * ch > end) return false;
        uint64_t sum = 0;
        for (uint8_t i = 0; i < ch; i++) {
            uint32_t v; memcpy(&v, p, 4); p += 4; sum += ntohl(v);
        }
        int32_t new_vol = ch ? (int32_t)(((sum / ch) * 100u + 32768u) / 65536u) : g_sink_vol;
        bool new_muted = g_sink_muted;
        if (p < end && (*p == PA_TAG_BOOL_TRUE || *p == PA_TAG_BOOL_FALSE)) {
            new_muted = (*p == PA_TAG_BOOL_TRUE);
        }
        bool changed = (new_vol != g_sink_vol || new_muted != g_sink_muted);
        g_sink_vol = new_vol;
        g_sink_muted = new_muted;
        return changed;
    }
    return false;
}

int32_t sys_audio_init(void) {
    const char *rt = getenv("XDG_RUNTIME_DIR");
    if (!rt) return -1;
    struct sockaddr_un sa = { .sun_family = AF_UNIX };
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s/pulse/native", rt);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) { close(fd); return -1; }

    uint8_t cookie[256] = {0};
    char cpath[256];
    const char *home = getenv("HOME");
    if (home) {
        snprintf(cpath, sizeof(cpath), "%s/.config/pulse/cookie", home);
        FILE *cf = fopen(cpath, "rb");
        if (cf) { size_t r = fread(cookie, 1, 256, cf); (void)r; fclose(cf); }
    }

    uint8_t buf[512]; uint32_t hdr[5]; uint8_t rx[4096];
    size_t off = 0;
    off += pa_put_u32(buf + off, PA_CMD_AUTH);
    off += pa_put_u32(buf + off, 0);
    off += pa_put_u32(buf + off, 32);
    off += pa_put_arb(buf + off, cookie, 256);
    if (!pa_send(fd, buf, (uint32_t)off) || !pa_read_exact(fd, hdr, 20)) { close(fd); return -1; }
    uint32_t plen = ntohl(hdr[0]);
    if (plen > sizeof(rx) || !pa_read_exact(fd, rx, plen)) { close(fd); return -1; }
    const uint8_t *p = rx, *end = rx + plen;
    uint32_t cmd = 0;
    if (!pa_read_u32(&p, end, &cmd) || cmd != PA_CMD_REPLY) { close(fd); return -1; }

    off = 0;
    off += pa_put_u32(buf + off, PA_CMD_SET_CLIENT_NAME);
    off += pa_put_u32(buf + off, 1);
    buf[off++] = PA_TAG_PROPLIST;
    off += pa_put_str(buf + off, "application.name");
    off += pa_put_u32(buf + off, 4);
    off += pa_put_arb(buf + off, "bar", 4);
    buf[off++] = PA_TAG_STRING_NULL;
    if (!pa_send(fd, buf, (uint32_t)off) || !pa_read_exact(fd, hdr, 20)) { close(fd); return -1; }
    plen = ntohl(hdr[0]);
    if (plen > sizeof(rx) || !pa_read_exact(fd, rx, plen)) { close(fd); return -1; }

    off = 0;
    off += pa_put_u32(buf + off, PA_CMD_SUBSCRIBE);
    off += pa_put_u32(buf + off, 2);
    off += pa_put_u32(buf + off, 0x0081u); /* PA_SUBSCRIPTION_MASK_SINK | SERVER */
    if (!pa_send(fd, buf, (uint32_t)off) || !pa_read_exact(fd, hdr, 20)) { close(fd); return -1; }
    plen = ntohl(hdr[0]);
    if (plen > sizeof(rx) || !pa_read_exact(fd, rx, plen)) { close(fd); return -1; }

    g_pa_fd = fd;
    g_pa_rx_len = 0;
    g_pa_def_sink[0] = '\0';
    pa_req_server_info(fd);
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    return fd;
}

void sys_audio_shutdown(void) {
    if (g_pa_fd >= 0) { close(g_pa_fd); g_pa_fd = -1; }
    g_pa_rx_len = 0;
}

int32_t sys_audio_fd(void) { return g_pa_fd; }

bool sys_audio_dispatch(void) {
    if (g_pa_fd < 0) return false;
    bool changed = false;
    for (;;) {
        if (g_pa_rx_len < sizeof(g_pa_rx)) {
            ssize_t r = read(g_pa_fd, g_pa_rx + g_pa_rx_len, sizeof(g_pa_rx) - g_pa_rx_len);
            if (r > 0) g_pa_rx_len += (size_t)r;
            else if (r == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
                sys_audio_shutdown();
                break;
            } else {
                break;
            }
        } else {
            break;
        }
    }
    size_t pos = 0;
    while (pos + 20 <= g_pa_rx_len) {
        uint32_t plen_be;
        memcpy(&plen_be, g_pa_rx + pos, 4);
        uint32_t plen = ntohl(plen_be);
        if (plen > sizeof(g_pa_rx) - 20) { sys_audio_shutdown(); return changed; }
        if (pos + 20 + plen > g_pa_rx_len) break;
        if (pa_handle_packet(g_pa_rx + pos + 20, plen)) changed = true;
        pos += 20 + plen;
    }
    if (pos > 0) {
        g_pa_rx_len -= pos;
        if (g_pa_rx_len > 0) memmove(g_pa_rx, g_pa_rx + pos, g_pa_rx_len);
    }
    return changed;
}
bool sys_audio_sink_muted(void) { return g_sink_muted; }
int32_t sys_audio_source_vol(void) { return g_source_vol; }
bool sys_audio_source_muted(void) { return g_source_muted; }
int32_t sys_audio_sink_count(void) { return g_sink_count; }
int32_t sys_audio_sink_id(int32_t i) { return (i >= 0 && i < g_sink_count) ? g_sinks[i].id : 0; }
uint64_t sys_audio_sink_name(int32_t i) { return (i >= 0 && i < g_sink_count) ? (uint64_t)(uintptr_t)g_sinks[i].name : 0; }
bool sys_audio_sink_is_default(int32_t i) { return (i >= 0 && i < g_sink_count) ? g_sinks[i].is_default : false; }
int32_t sys_audio_source_count(void) { return g_source_count; }
int32_t sys_audio_source_id(int32_t i) { return (i >= 0 && i < g_source_count) ? g_sources[i].id : 0; }
uint64_t sys_audio_source_name(int32_t i) { return (i >= 0 && i < g_source_count) ? (uint64_t)(uintptr_t)g_sources[i].name : 0; }
bool sys_audio_source_is_default(int32_t i) { return (i >= 0 && i < g_source_count) ? g_sources[i].is_default : false; }

static void run_sync(const char *cmd) { int r = system(cmd); (void)r; }

void sys_audio_set_sink_vol(int32_t pct) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "wpctl set-volume @DEFAULT_AUDIO_SINK@ %d%% 2>/dev/null", pct);
    run_sync(cmd);
    g_sink_vol = pct;
}
void sys_audio_toggle_sink_mute(void) {
    run_sync("wpctl set-mute @DEFAULT_AUDIO_SINK@ toggle 2>/dev/null");
    g_sink_muted = !g_sink_muted;
}
void sys_audio_set_default_sink(int32_t id) {
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "wpctl set-default %d 2>/dev/null", id);
    run_sync(cmd);
    sys_audio_refresh();
}
void sys_audio_set_source_vol(int32_t pct) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "wpctl set-volume @DEFAULT_AUDIO_SOURCE@ %d%% 2>/dev/null", pct);
    run_sync(cmd);
    g_source_vol = pct;
}
void sys_audio_toggle_source_mute(void) {
    run_sync("wpctl set-mute @DEFAULT_AUDIO_SOURCE@ toggle 2>/dev/null");
    g_source_muted = !g_source_muted;
}
void sys_audio_set_default_source(int32_t id) {
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "wpctl set-default %d 2>/dev/null", id);
    run_sync(cmd);
    sys_audio_refresh();
}

/* ---- D-Bus: NetworkManager, BlueZ, login1 ---- */
static DBusConnection *g_dbus = NULL;
static int g_dbus_fd = -1;

static dbus_bool_t watch_add(DBusWatch *w, void *data) {
    (void)data;
    if (dbus_watch_get_enabled(w) && (dbus_watch_get_flags(w) & DBUS_WATCH_READABLE)) {
        g_dbus_fd = dbus_watch_get_unix_fd(w);
    }
    return TRUE;
}
static void watch_remove(DBusWatch *w, void *data) { (void)w; (void)data; }
static void watch_toggle(DBusWatch *w, void *data) { (void)w; (void)data; }

int32_t sys_dbus_init(void) {
    DBusError err;
    dbus_error_init(&err);
    g_dbus = dbus_bus_get(DBUS_BUS_SYSTEM, &err);
    if (dbus_error_is_set(&err) || !g_dbus) {
        dbus_error_free(&err);
        return -1;
    }
    dbus_connection_set_exit_on_disconnect(g_dbus, FALSE);
    dbus_connection_set_watch_functions(g_dbus, watch_add, watch_remove, watch_toggle, NULL, NULL);
    dbus_bus_add_match(g_dbus, "type='signal',interface='org.freedesktop.NetworkManager',member='StateChanged'", &err);
    dbus_error_free(&err);
    dbus_bus_add_match(g_dbus, "type='signal',sender='org.freedesktop.NetworkManager',interface='org.freedesktop.DBus.Properties',member='PropertiesChanged'", &err);
    dbus_error_free(&err);
    dbus_bus_add_match(g_dbus, "type='signal',sender='org.bluez',interface='org.freedesktop.DBus.Properties',member='PropertiesChanged'", &err);
    dbus_error_free(&err);
    dbus_connection_flush(g_dbus);
    return g_dbus_fd;
}

void sys_dbus_shutdown(void) {
    if (g_dbus) { dbus_connection_unref(g_dbus); g_dbus = NULL; }
    g_dbus_fd = -1;
}

int32_t sys_dbus_dispatch(void) {
    if (!g_dbus) return 0;
    int32_t mask = 0;
    dbus_connection_read_write(g_dbus, 0);
    DBusMessage *msg;
    while ((msg = dbus_connection_pop_message(g_dbus)) != NULL) {
        if (dbus_message_get_type(msg) == DBUS_MESSAGE_TYPE_SIGNAL) {
            const char *path = dbus_message_get_path(msg);
            const char *iface = dbus_message_get_interface(msg);
            if ((path && strstr(path, "NetworkManager")) || (iface && strstr(iface, "NetworkManager"))) {
                mask |= 1;
            } else if ((path && strstr(path, "bluez")) || (iface && strstr(iface, "bluez"))) {
                mask |= 2;
            } else {
                mask |= 3;
            }
        }
        dbus_message_unref(msg);
    }
    return mask;
}

/* Helper: D-Bus Properties.Get */
static DBusMessage *dbus_get_prop(const char *dest, const char *path, const char *iface, const char *prop) {
    if (!g_dbus) return NULL;
    DBusMessage *msg = dbus_message_new_method_call(dest, path, "org.freedesktop.DBus.Properties", "Get");
    if (!msg) return NULL;
    dbus_message_append_args(msg, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID);
    DBusError err; dbus_error_init(&err);
    DBusMessage *rep = dbus_connection_send_with_reply_and_block(g_dbus, msg, 400, &err);
    dbus_message_unref(msg);
    dbus_error_free(&err);
    return rep;
}

static bool dbus_get_bool_prop(const char *dest, const char *path, const char *iface, const char *prop, bool def) {
    DBusMessage *rep = dbus_get_prop(dest, path, iface, prop);
    if (!rep) return def;
    DBusMessageIter it, var;
    bool val = def;
    if (dbus_message_iter_init(rep, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_VARIANT) {
        dbus_message_iter_recurse(&it, &var);
        if (dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_BOOLEAN) {
            dbus_bool_t b = FALSE;
            dbus_message_iter_get_basic(&var, &b);
            val = (b != FALSE);
        }
    }
    dbus_message_unref(rep);
    return val;
}

static uint32_t dbus_get_u32_prop(const char *dest, const char *path, const char *iface, const char *prop, uint32_t def) {
    DBusMessage *rep = dbus_get_prop(dest, path, iface, prop);
    if (!rep) return def;
    DBusMessageIter it, var;
    uint32_t val = def;
    if (dbus_message_iter_init(rep, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_VARIANT) {
        dbus_message_iter_recurse(&it, &var);
        if (dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_UINT32) {
            dbus_message_iter_get_basic(&var, &val);
        }
    }
    dbus_message_unref(rep);
    return val;
}

static void dbus_get_str_prop(const char *dest, const char *path, const char *iface, const char *prop, char *out, size_t cap) {
    out[0] = '\0';
    DBusMessage *rep = dbus_get_prop(dest, path, iface, prop);
    if (!rep) return;
    DBusMessageIter it, var;
    if (dbus_message_iter_init(rep, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_VARIANT) {
        dbus_message_iter_recurse(&it, &var);
        if (dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_STRING ||
            dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_OBJECT_PATH) {
            const char *s = NULL;
            dbus_message_iter_get_basic(&var, &s);
            if (s) snprintf(out, cap, "%s", s);
        }
    }
    dbus_message_unref(rep);
}

static void dbus_set_bool_prop(const char *dest, const char *path, const char *iface, const char *prop, bool val) {
    if (!g_dbus) return;
    DBusMessage *msg = dbus_message_new_method_call(dest, path, "org.freedesktop.DBus.Properties", "Set");
    if (!msg) return;
    DBusMessageIter it, var;
    dbus_message_iter_init_append(msg, &it);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &iface);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &prop);
    dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "b", &var);
    dbus_bool_t b = val ? TRUE : FALSE;
    dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b);
    dbus_message_iter_close_container(&it, &var);
    DBusError err; dbus_error_init(&err);
    DBusMessage *rep = dbus_connection_send_with_reply_and_block(g_dbus, msg, 500, &err);
    dbus_message_unref(msg);
    if (rep) dbus_message_unref(rep);
    dbus_error_free(&err);
}

/* ---- NetworkManager ---- */
#define MAX_APS 24
typedef struct {
    char ssid[64];
    int32_t strength;
    bool active;
} wifi_ap_t;

static int32_t g_net_type = 0;
static char g_net_label[64] = "Offline";
static char g_net_ip[64] = "";
static bool g_net_has_wifi = false;
static bool g_net_wifi_en = false;
static char g_wifi_dev_path[128] = "";
static char g_active_conn_path[128] = "";
static wifi_ap_t g_aps[MAX_APS];
static int g_ap_count = 0;

void sys_net_refresh(void) {
    g_net_type = 0;
    snprintf(g_net_label, sizeof(g_net_label), "Offline");
    g_net_ip[0] = '\0';
    g_net_has_wifi = false;
    g_wifi_dev_path[0] = '\0';
    g_active_conn_path[0] = '\0';
    g_ap_count = 0;
    if (!g_dbus) return;

    g_net_wifi_en = dbus_get_bool_prop("org.freedesktop.NetworkManager",
        "/org/freedesktop/NetworkManager", "org.freedesktop.NetworkManager", "WirelessEnabled", false);

    DBusMessage *rep = dbus_get_prop("org.freedesktop.NetworkManager",
        "/org/freedesktop/NetworkManager", "org.freedesktop.NetworkManager", "Devices");
    if (!rep) return;
    DBusMessageIter it, var, arr;
    if (dbus_message_iter_init(rep, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_VARIANT) {
        dbus_message_iter_recurse(&it, &var);
        if (dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_ARRAY) {
            dbus_message_iter_recurse(&var, &arr);
            while (dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_OBJECT_PATH) {
                const char *dpath = NULL;
                dbus_message_iter_get_basic(&arr, &dpath);
                if (dpath) {
                    uint32_t dtype = dbus_get_u32_prop("org.freedesktop.NetworkManager", dpath, "org.freedesktop.NetworkManager.Device", "DeviceType", 0);
                    uint32_t state = dbus_get_u32_prop("org.freedesktop.NetworkManager", dpath, "org.freedesktop.NetworkManager.Device", "State", 0);
                    if (dtype == 2) { /* Wi-Fi */
                        g_net_has_wifi = true;
                        snprintf(g_wifi_dev_path, sizeof(g_wifi_dev_path), "%s", dpath);
                    }
                    if (state == 100 && (dtype == 1 || dtype == 2)) { /* Activated */
                        char iface[64];
                        dbus_get_str_prop("org.freedesktop.NetworkManager", dpath, "org.freedesktop.NetworkManager.Device", "Interface", iface, sizeof(iface));
                        dbus_get_str_prop("org.freedesktop.NetworkManager", dpath, "org.freedesktop.NetworkManager.Device", "ActiveConnection", g_active_conn_path, sizeof(g_active_conn_path));
                        if (dtype == 1 && g_net_type == 0) {
                            g_net_type = 1;
                            snprintf(g_net_label, sizeof(g_net_label), "%s", iface[0] ? iface : "Ethernet");
                        } else if (dtype == 2) {
                            g_net_type = 2;
                            char ap_path[128];
                            dbus_get_str_prop("org.freedesktop.NetworkManager", dpath, "org.freedesktop.NetworkManager.Device.Wireless", "ActiveAccessPoint", ap_path, sizeof(ap_path));
                            snprintf(g_net_label, sizeof(g_net_label), "%s", iface[0] ? iface : "Wi-Fi");
                            if (ap_path[0] && strcmp(ap_path, "/") != 0) {
                                DBusMessage *srep = dbus_get_prop("org.freedesktop.NetworkManager", ap_path, "org.freedesktop.NetworkManager.AccessPoint", "Ssid");
                                if (srep) {
                                    DBusMessageIter si, sv, sa;
                                    if (dbus_message_iter_init(srep, &si) && dbus_message_iter_get_arg_type(&si) == DBUS_TYPE_VARIANT) {
                                        dbus_message_iter_recurse(&si, &sv);
                                        if (dbus_message_iter_get_arg_type(&sv) == DBUS_TYPE_ARRAY) {
                                            dbus_message_iter_recurse(&sv, &sa);
                                            const uint8_t *bytes = NULL; int blen = 0;
                                            dbus_message_iter_get_fixed_array(&sa, &bytes, &blen);
                                            if (bytes && blen > 0) {
                                                int cl = blen < 63 ? blen : 63;
                                                memcpy(g_net_label, bytes, (size_t)cl);
                                                g_net_label[cl] = '\0';
                                            }
                                        }
                                    }
                                    dbus_message_unref(srep);
                                }
                            }
                        }
                        /* IPv4 address */
                        char ip4_path[128];
                        dbus_get_str_prop("org.freedesktop.NetworkManager", dpath, "org.freedesktop.NetworkManager.Device", "Ip4Config", ip4_path, sizeof(ip4_path));
                        if (ip4_path[0] && strcmp(ip4_path, "/") != 0) {
                            DBusMessage *irep = dbus_get_prop("org.freedesktop.NetworkManager", ip4_path, "org.freedesktop.NetworkManager.IP4Config", "AddressData");
                            if (irep) {
                                DBusMessageIter ii, iv, ia, ad, de, kv;
                                if (dbus_message_iter_init(irep, &ii) && dbus_message_iter_get_arg_type(&ii) == DBUS_TYPE_VARIANT) {
                                    dbus_message_iter_recurse(&ii, &iv);
                                    if (dbus_message_iter_get_arg_type(&iv) == DBUS_TYPE_ARRAY) {
                                        dbus_message_iter_recurse(&iv, &ia);
                                        if (dbus_message_iter_get_arg_type(&ia) == DBUS_TYPE_ARRAY) {
                                            dbus_message_iter_recurse(&ia, &ad);
                                            while (dbus_message_iter_get_arg_type(&ad) == DBUS_TYPE_DICT_ENTRY) {
                                                dbus_message_iter_recurse(&ad, &de);
                                                const char *k = NULL;
                                                dbus_message_iter_get_basic(&de, &k);
                                                if (k && strcmp(k, "address") == 0) {
                                                    dbus_message_iter_next(&de);
                                                    dbus_message_iter_recurse(&de, &kv);
                                                    const char *addr = NULL;
                                                    if (dbus_message_iter_get_arg_type(&kv) == DBUS_TYPE_STRING) {
                                                        dbus_message_iter_get_basic(&kv, &addr);
                                                        if (addr) snprintf(g_net_ip, sizeof(g_net_ip), "%s", addr);
                                                    }
                                                }
                                                dbus_message_iter_next(&ad);
                                            }
                                        }
                                    }
                                }
                                dbus_message_unref(irep);
                            }
                        }
                    }
                }
                dbus_message_iter_next(&arr);
            }
        }
    }
    dbus_message_unref(rep);

    /* List Wi-Fi APs if wireless device exists */
    if (g_net_has_wifi && g_net_wifi_en && g_wifi_dev_path[0]) {
        DBusMessage *aprep = dbus_get_prop("org.freedesktop.NetworkManager", g_wifi_dev_path,
            "org.freedesktop.NetworkManager.Device.Wireless", "AccessPoints");
        if (aprep) {
            DBusMessageIter ai, av, aa;
            if (dbus_message_iter_init(aprep, &ai) && dbus_message_iter_get_arg_type(&ai) == DBUS_TYPE_VARIANT) {
                dbus_message_iter_recurse(&ai, &av);
                if (dbus_message_iter_get_arg_type(&av) == DBUS_TYPE_ARRAY) {
                    dbus_message_iter_recurse(&av, &aa);
                    while (dbus_message_iter_get_arg_type(&aa) == DBUS_TYPE_OBJECT_PATH && g_ap_count < MAX_APS) {
                        const char *ap = NULL;
                        dbus_message_iter_get_basic(&aa, &ap);
                        if (ap) {
                            char ssid[64] = "";
                            DBusMessage *sr = dbus_get_prop("org.freedesktop.NetworkManager", ap, "org.freedesktop.NetworkManager.AccessPoint", "Ssid");
                            if (sr) {
                                DBusMessageIter si, sv, sa;
                                if (dbus_message_iter_init(sr, &si) && dbus_message_iter_get_arg_type(&si) == DBUS_TYPE_VARIANT) {
                                    dbus_message_iter_recurse(&si, &sv);
                                    if (dbus_message_iter_get_arg_type(&sv) == DBUS_TYPE_ARRAY) {
                                        dbus_message_iter_recurse(&sv, &sa);
                                        const uint8_t *b = NULL; int bl = 0;
                                        dbus_message_iter_get_fixed_array(&sa, &b, &bl);
                                        if (b && bl > 0) { int cl = bl < 63 ? bl : 63; memcpy(ssid, b, (size_t)cl); ssid[cl] = '\0'; }
                                    }
                                }
                                dbus_message_unref(sr);
                            }
                            if (ssid[0]) {
                                bool dup = false;
                                for (int k = 0; k < g_ap_count; k++) if (strcmp(g_aps[k].ssid, ssid) == 0) dup = true;
                                if (!dup) {
                                    uint8_t str = 0;
                                    DBusMessage *strr = dbus_get_prop("org.freedesktop.NetworkManager", ap, "org.freedesktop.NetworkManager.AccessPoint", "Strength");
                                    if (strr) {
                                        DBusMessageIter ti, tv;
                                        if (dbus_message_iter_init(strr, &ti) && dbus_message_iter_get_arg_type(&ti) == DBUS_TYPE_VARIANT) {
                                            dbus_message_iter_recurse(&ti, &tv);
                                            if (dbus_message_iter_get_arg_type(&tv) == DBUS_TYPE_BYTE) dbus_message_iter_get_basic(&tv, &str);
                                        }
                                        dbus_message_unref(strr);
                                    }
                                    snprintf(g_aps[g_ap_count].ssid, 64, "%s", ssid);
                                    g_aps[g_ap_count].strength = (int32_t)str;
                                    g_aps[g_ap_count].active = (g_net_type == 2 && strcmp(g_net_label, ssid) == 0);
                                    g_ap_count++;
                                }
                            }
                        }
                        dbus_message_iter_next(&aa);
                    }
                }
            }
            dbus_message_unref(aprep);
        }
    }
}

int32_t sys_net_type(void) { return g_net_type; }
uint64_t sys_net_label(void) { return (uint64_t)(uintptr_t)g_net_label; }
uint64_t sys_net_ip(void) { return (uint64_t)(uintptr_t)g_net_ip; }
bool sys_net_has_wifi(void) { return g_net_has_wifi; }
bool sys_net_wifi_enabled(void) { return g_net_wifi_en; }
int32_t sys_net_ap_count(void) { return g_ap_count; }
uint64_t sys_net_ap_ssid(int32_t i) { return (i >= 0 && i < g_ap_count) ? (uint64_t)(uintptr_t)g_aps[i].ssid : 0; }
int32_t sys_net_ap_strength(int32_t i) { return (i >= 0 && i < g_ap_count) ? g_aps[i].strength : 0; }
bool sys_net_ap_active(int32_t i) { return (i >= 0 && i < g_ap_count) ? g_aps[i].active : false; }

void sys_net_set_wifi(bool enabled) {
    dbus_set_bool_prop("org.freedesktop.NetworkManager",
        "/org/freedesktop/NetworkManager", "org.freedesktop.NetworkManager", "WirelessEnabled", enabled);
    sys_net_refresh();
}

void sys_net_scan_wifi(void) {
    if (!g_dbus || !g_wifi_dev_path[0]) return;
    DBusMessage *msg = dbus_message_new_method_call("org.freedesktop.NetworkManager", g_wifi_dev_path,
        "org.freedesktop.NetworkManager.Device.Wireless", "RequestScan");
    if (!msg) return;
    DBusMessageIter it, arr;
    dbus_message_iter_init_append(msg, &it);
    dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &arr);
    dbus_message_iter_close_container(&it, &arr);
    dbus_connection_send(g_dbus, msg, NULL);
    dbus_connection_flush(g_dbus);
    dbus_message_unref(msg);
}

void sys_net_connect_wifi(gs_str_t ssid) {
    char sbuf[128], cmd[256];
    gs_to_cstr(ssid, sbuf, sizeof(sbuf));
    if (!sbuf[0]) return;
    snprintf(cmd, sizeof(cmd), "nmcli device wifi connect '%s' 2>/dev/null &", sbuf);
    spawn_sh(cmd);
}

void sys_net_disconnect(void) {
    if (!g_dbus || !g_active_conn_path[0]) return;
    DBusMessage *msg = dbus_message_new_method_call("org.freedesktop.NetworkManager",
        "/org/freedesktop/NetworkManager", "org.freedesktop.NetworkManager", "DeactivateConnection");
    if (!msg) return;
    const char *p = g_active_conn_path;
    dbus_message_append_args(msg, DBUS_TYPE_OBJECT_PATH, &p, DBUS_TYPE_INVALID);
    DBusError err; dbus_error_init(&err);
    DBusMessage *rep = dbus_connection_send_with_reply_and_block(g_dbus, msg, 500, &err);
    dbus_message_unref(msg);
    if (rep) dbus_message_unref(rep);
    dbus_error_free(&err);
    sys_net_refresh();
}

/* ---- BlueZ via D-Bus ---- */
#define MAX_BT_DEVS 24
typedef struct {
    char path[128];
    char name[64];
    char addr[32];
    bool connected;
    bool paired;
} bt_dev_t;

static bool g_bt_present = false;
static bool g_bt_powered = false;
static char g_bt_adapter[128] = "";
static bt_dev_t g_bt_devs[MAX_BT_DEVS];
static int g_bt_count = 0;

void sys_bt_refresh(void) {
    g_bt_present = false;
    g_bt_powered = false;
    g_bt_adapter[0] = '\0';
    g_bt_count = 0;
    if (!g_dbus) return;

    DBusMessage *msg = dbus_message_new_method_call("org.bluez", "/",
        "org.freedesktop.DBus.ObjectManager", "GetManagedObjects");
    if (!msg) return;
    DBusError err; dbus_error_init(&err);
    DBusMessage *rep = dbus_connection_send_with_reply_and_block(g_dbus, msg, 300, &err);
    dbus_message_unref(msg);
    dbus_error_free(&err);
    if (!rep) return;

    DBusMessageIter it, objs, obj, ifaces, iface, props, prop, val;
    if (dbus_message_iter_init(rep, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_ARRAY) {
        dbus_message_iter_recurse(&it, &objs);
        while (dbus_message_iter_get_arg_type(&objs) == DBUS_TYPE_DICT_ENTRY) {
            dbus_message_iter_recurse(&objs, &obj);
            const char *opath = NULL;
            dbus_message_iter_get_basic(&obj, &opath);
            dbus_message_iter_next(&obj);
            dbus_message_iter_recurse(&obj, &ifaces);
            while (dbus_message_iter_get_arg_type(&ifaces) == DBUS_TYPE_DICT_ENTRY) {
                dbus_message_iter_recurse(&ifaces, &iface);
                const char *iname = NULL;
                dbus_message_iter_get_basic(&iface, &iname);
                dbus_message_iter_next(&iface);
                if (iname && strcmp(iname, "org.bluez.Adapter1") == 0) {
                    g_bt_present = true;
                    snprintf(g_bt_adapter, sizeof(g_bt_adapter), "%s", opath);
                    dbus_message_iter_recurse(&iface, &props);
                    while (dbus_message_iter_get_arg_type(&props) == DBUS_TYPE_DICT_ENTRY) {
                        dbus_message_iter_recurse(&props, &prop);
                        const char *k = NULL; dbus_message_iter_get_basic(&prop, &k);
                        dbus_message_iter_next(&prop);
                        dbus_message_iter_recurse(&prop, &val);
                        if (k && strcmp(k, "Powered") == 0 && dbus_message_iter_get_arg_type(&val) == DBUS_TYPE_BOOLEAN) {
                            dbus_bool_t b = FALSE; dbus_message_iter_get_basic(&val, &b);
                            g_bt_powered = (b != FALSE);
                        }
                        dbus_message_iter_next(&props);
                    }
                } else if (iname && strcmp(iname, "org.bluez.Device1") == 0 && g_bt_count < MAX_BT_DEVS) {
                    bt_dev_t *bd = &g_bt_devs[g_bt_count];
                    memset(bd, 0, sizeof(*bd));
                    snprintf(bd->path, sizeof(bd->path), "%s", opath);
                    dbus_message_iter_recurse(&iface, &props);
                    while (dbus_message_iter_get_arg_type(&props) == DBUS_TYPE_DICT_ENTRY) {
                        dbus_message_iter_recurse(&props, &prop);
                        const char *k = NULL; dbus_message_iter_get_basic(&prop, &k);
                        dbus_message_iter_next(&prop);
                        dbus_message_iter_recurse(&prop, &val);
                        int vt = dbus_message_iter_get_arg_type(&val);
                        if (k && strcmp(k, "Alias") == 0 && vt == DBUS_TYPE_STRING) {
                            const char *s = NULL; dbus_message_iter_get_basic(&val, &s);
                            if (s) snprintf(bd->name, sizeof(bd->name), "%s", s);
                        } else if (k && strcmp(k, "Address") == 0 && vt == DBUS_TYPE_STRING) {
                            const char *s = NULL; dbus_message_iter_get_basic(&val, &s);
                            if (s) snprintf(bd->addr, sizeof(bd->addr), "%s", s);
                        } else if (k && strcmp(k, "Connected") == 0 && vt == DBUS_TYPE_BOOLEAN) {
                            dbus_bool_t b = FALSE; dbus_message_iter_get_basic(&val, &b);
                            bd->connected = (b != FALSE);
                        } else if (k && strcmp(k, "Paired") == 0 && vt == DBUS_TYPE_BOOLEAN) {
                            dbus_bool_t b = FALSE; dbus_message_iter_get_basic(&val, &b);
                            bd->paired = (b != FALSE);
                        }
                        dbus_message_iter_next(&props);
                    }
                    if (!bd->name[0]) snprintf(bd->name, sizeof(bd->name), "%s", bd->addr);
                    g_bt_count++;
                }
                dbus_message_iter_next(&ifaces);
            }
            dbus_message_iter_next(&objs);
        }
    }
    dbus_message_unref(rep);
}

bool sys_bt_present(void) { return g_bt_present; }
bool sys_bt_powered(void) { return g_bt_powered; }
int32_t sys_bt_dev_count(void) { return g_bt_count; }
uint64_t sys_bt_dev_name(int32_t i) { return (i >= 0 && i < g_bt_count) ? (uint64_t)(uintptr_t)g_bt_devs[i].name : 0; }
uint64_t sys_bt_dev_addr(int32_t i) { return (i >= 0 && i < g_bt_count) ? (uint64_t)(uintptr_t)g_bt_devs[i].addr : 0; }
bool sys_bt_dev_connected(int32_t i) { return (i >= 0 && i < g_bt_count) ? g_bt_devs[i].connected : false; }
bool sys_bt_dev_paired(int32_t i) { return (i >= 0 && i < g_bt_count) ? g_bt_devs[i].paired : false; }

void sys_bt_set_powered(bool on) {
    if (!g_bt_adapter[0]) return;
    dbus_set_bool_prop("org.bluez", g_bt_adapter, "org.bluez.Adapter1", "Powered", on);
    sys_bt_refresh();
}
void sys_bt_scan(bool start) {
    if (!g_dbus || !g_bt_adapter[0]) return;
    DBusMessage *msg = dbus_message_new_method_call("org.bluez", g_bt_adapter,
        "org.bluez.Adapter1", start ? "StartDiscovery" : "StopDiscovery");
    if (!msg) return;
    dbus_connection_send(g_dbus, msg, NULL);
    dbus_connection_flush(g_dbus);
    dbus_message_unref(msg);
}
void sys_bt_toggle_dev(int32_t i) {
    if (!g_dbus || i < 0 || i >= g_bt_count) return;
    const char *method = g_bt_devs[i].connected ? "Disconnect" : "Connect";
    DBusMessage *msg = dbus_message_new_method_call("org.bluez", g_bt_devs[i].path, "org.bluez.Device1", method);
    if (!msg) return;
    dbus_connection_send(g_dbus, msg, NULL);
    dbus_connection_flush(g_dbus);
    dbus_message_unref(msg);
}

/* ---- Power Actions ---- */
static void login1_call(const char *method) {
    if (!g_dbus) return;
    DBusMessage *msg = dbus_message_new_method_call("org.freedesktop.login1",
        "/org/freedesktop/login1", "org.freedesktop.login1.Manager", method);
    if (!msg) return;
    dbus_bool_t interactive = TRUE;
    dbus_message_append_args(msg, DBUS_TYPE_BOOLEAN, &interactive, DBUS_TYPE_INVALID);
    dbus_connection_send(g_dbus, msg, NULL);
    dbus_connection_flush(g_dbus);
    dbus_message_unref(msg);
}

void sys_power_action(int32_t action) {
    if (action == 0) {
        spawn_sh("if command -v tao-lock >/dev/null 2>&1; then tao-lock; else swaylock; fi");
    } else if (action == 1) {
        spawn_sh("labwc --exit");
    } else if (action == 2) {
        login1_call("Suspend");
    } else if (action == 3) {
        login1_call("Reboot");
    } else if (action == 4) {
        login1_call("PowerOff");
    }
}

/* ---- Persistent Settings (~/.config/bar/config & ~/.config/bar/themes/) ---- */
typedef struct {
    int32_t theme_id;
    char custom_theme[64];
    bool icons;
    int32_t pos;       /* 0=bottom, 1=top */
    int32_t height;    /* 30..44, default 34 */
    int32_t font_size; /* 9..12, default 10 */
    /* Mini mode (bar mini). Defaults reproduce the thin swaybar look. */
    int32_t mini_height;     /* 18..32, default 20 */
    int32_t mini_font_size;  /* 7..12, default 9 */
    bool mini_show_ws, mini_show_ram, mini_show_disk, mini_show_net, mini_show_layout, mini_show_clock;
    uint32_t mini_bg, mini_fg, mini_ws_bg, mini_ws_fg, mini_ws_active_bg, mini_ws_active_fg;
} bar_cfg_t;

static uint32_t mini_color_parse(const char *s, uint32_t dflt) {
    if (!s || !*s) return dflt;
    char *end = NULL;
    unsigned long v = strtoul(s, &end, 16);
    if (end == s) return dflt;
    if (end - s >= 8) return (uint32_t)v; /* already RRGGBBAA */
    return ((uint32_t)v << 8) | 0xFFu;     /* RRGGBB -> RRGGBBFF */
}

static void bar_cfg_load(bar_cfg_t *c) {
    c->theme_id = 0;
    c->custom_theme[0] = '\0';
    c->icons = true;
    c->pos = 0;
    c->height = 34;
    c->font_size = 10;
    c->mini_height = 20;
    c->mini_font_size = 9;
    c->mini_show_ws = c->mini_show_ram = c->mini_show_disk = true;
    c->mini_show_net = c->mini_show_layout = c->mini_show_clock = true;
    c->mini_bg = 0x323232FFu;
    c->mini_fg = 0xFFFFFFFFu;
    c->mini_ws_bg = 0x7AD8EDFFu;
    c->mini_ws_fg = 0x5C5C5CFFu;
    c->mini_ws_active_bg = 0x285577FFu;
    c->mini_ws_active_fg = 0xFFFFFFFFu;
    const char *home = getenv("HOME");
    if (!home) return;
    char path[256];
    snprintf(path, sizeof(path), "%s/.config/bar/config", home);
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[160];
    while (fgets(line, sizeof(line), f)) {
        char *nl = strpbrk(line, "\r\n"); if (nl) *nl = '\0';
        if (strncmp(line, "theme=custom:", 13) == 0 && line[13]) {
            c->theme_id = -1;
            snprintf(c->custom_theme, sizeof(c->custom_theme), "%s", line + 13);
        } else if (strncmp(line, "theme=", 6) == 0) {
            c->theme_id = atoi(line + 6);
            c->custom_theme[0] = '\0';
        } else if (strncmp(line, "icons=", 6) == 0) {
            c->icons = (atoi(line + 6) != 0);
        } else if (strncmp(line, "position=", 9) == 0) {
            c->pos = (strcmp(line + 9, "top") == 0) ? 1 : 0;
        } else if (strncmp(line, "height=", 7) == 0) {
            int h = atoi(line + 7);
            if (h >= 26 && h <= 48) c->height = h;
        } else if (strncmp(line, "font_size=", 10) == 0) {
            int fs = atoi(line + 10);
            if (fs >= 8 && fs <= 14) c->font_size = fs;
        } else if (strncmp(line, "mini_height=", 12) == 0) {
            int h = atoi(line + 12);
            if (h >= 18 && h <= 32) c->mini_height = h;
        } else if (strncmp(line, "mini_font_size=", 15) == 0) {
            int fs = atoi(line + 15);
            if (fs >= 7 && fs <= 12) c->mini_font_size = fs;
        } else if (strncmp(line, "mini_workspaces=", 16) == 0) {
            c->mini_show_ws = (atoi(line + 16) != 0);
        } else if (strncmp(line, "mini_ram=", 9) == 0) {
            c->mini_show_ram = (atoi(line + 9) != 0);
        } else if (strncmp(line, "mini_disk=", 10) == 0) {
            c->mini_show_disk = (atoi(line + 10) != 0);
        } else if (strncmp(line, "mini_net=", 10) == 0) {
            c->mini_show_net = (atoi(line + 10) != 0);
        } else if (strncmp(line, "mini_layout=", 12) == 0) {
            c->mini_show_layout = (atoi(line + 12) != 0);
        } else if (strncmp(line, "mini_clock=", 11) == 0) {
            c->mini_show_clock = (atoi(line + 11) != 0);
        } else if (strncmp(line, "mini_bg=", 8) == 0) {
            c->mini_bg = mini_color_parse(line + 8, c->mini_bg);
        } else if (strncmp(line, "mini_fg=", 8) == 0) {
            c->mini_fg = mini_color_parse(line + 8, c->mini_fg);
        } else if (strncmp(line, "mini_ws_bg=", 11) == 0) {
            c->mini_ws_bg = mini_color_parse(line + 11, c->mini_ws_bg);
        } else if (strncmp(line, "mini_ws_fg=", 11) == 0) {
            c->mini_ws_fg = mini_color_parse(line + 11, c->mini_ws_fg);
        } else if (strncmp(line, "mini_ws_active_bg=", 18) == 0) {
            c->mini_ws_active_bg = mini_color_parse(line + 18, c->mini_ws_active_bg);
        } else if (strncmp(line, "mini_ws_active_fg=", 18) == 0) {
            c->mini_ws_active_fg = mini_color_parse(line + 18, c->mini_ws_active_fg);
        }
    }
    fclose(f);
}

static void bar_cfg_save(const bar_cfg_t *c) {
    const char *home = getenv("HOME");
    if (!home) return;
    char dir[256], path[256];
    snprintf(dir, sizeof(dir), "%s/.config/bar", home);
    mkdir(dir, 0755);
    snprintf(path, sizeof(path), "%s/config", dir);
    FILE *f = fopen(path, "w");
    if (f) {
        if (c->custom_theme[0]) fprintf(f, "theme=custom:%s\n", c->custom_theme);
        else fprintf(f, "theme=%d\n", c->theme_id);
        fprintf(f, "icons=%d\n", c->icons ? 1 : 0);
        fprintf(f, "position=%s\n", c->pos ? "top" : "bottom");
        fprintf(f, "height=%d\n", c->height);
        fprintf(f, "font_size=%d\n", c->font_size);
        fprintf(f, "mini_height=%d\n", c->mini_height);
        fprintf(f, "mini_font_size=%d\n", c->mini_font_size);
        fprintf(f, "mini_workspaces=%d\nmini_ram=%d\nmini_disk=%d\nmini_net=%d\nmini_layout=%d\nmini_clock=%d\n",
                c->mini_show_ws ? 1 : 0, c->mini_show_ram ? 1 : 0, c->mini_show_disk ? 1 : 0,
                c->mini_show_net ? 1 : 0, c->mini_show_layout ? 1 : 0, c->mini_show_clock ? 1 : 0);
        fprintf(f, "mini_bg=%06X\nmini_fg=%06X\nmini_ws_bg=%06X\nmini_ws_fg=%06X\nmini_ws_active_bg=%06X\nmini_ws_active_fg=%06X\n",
                c->mini_bg >> 8, c->mini_fg >> 8, c->mini_ws_bg >> 8, c->mini_ws_fg >> 8,
                c->mini_ws_active_bg >> 8, c->mini_ws_active_fg >> 8);
        fclose(f);
    }
    run_sync("pkill -USR1 -x bar 2>/dev/null || true");
}

int32_t sys_cfg_read_theme(void) {
    bar_cfg_t c; bar_cfg_load(&c);
    return c.theme_id;
}
void sys_cfg_write_theme(int32_t theme_id) {
    bar_cfg_t c; bar_cfg_load(&c);
    c.theme_id = theme_id;
    c.custom_theme[0] = '\0';
    bar_cfg_save(&c);
}
bool sys_cfg_read_icons(void) { bar_cfg_t c; bar_cfg_load(&c); return c.icons; }
void sys_cfg_write_icons(bool enabled) { bar_cfg_t c; bar_cfg_load(&c); c.icons = enabled; bar_cfg_save(&c); }
int32_t sys_cfg_read_pos(void) { bar_cfg_t c; bar_cfg_load(&c); return c.pos; }
void sys_cfg_write_pos(int32_t pos) { bar_cfg_t c; bar_cfg_load(&c); c.pos = pos ? 1 : 0; bar_cfg_save(&c); }
int32_t sys_cfg_read_height(void) { bar_cfg_t c; bar_cfg_load(&c); return c.height; }
void sys_cfg_write_height(int32_t h) { bar_cfg_t c; bar_cfg_load(&c); c.height = h; bar_cfg_save(&c); }
int32_t sys_cfg_read_font_size(void) { bar_cfg_t c; bar_cfg_load(&c); return c.font_size; }
void sys_cfg_write_font_size(int32_t pt) { bar_cfg_t c; bar_cfg_load(&c); c.font_size = pt; bar_cfg_save(&c); }
bool sys_cfg_read_mini_show(int32_t segment) {
    bar_cfg_t c; bar_cfg_load(&c);
    switch (segment) {
        case 0: return c.mini_show_ws;
        case 1: return c.mini_show_ram;
        case 2: return c.mini_show_disk;
        case 3: return c.mini_show_net;
        case 4: return c.mini_show_layout;
        default: return c.mini_show_clock;
    }
}
uint32_t sys_cfg_read_mini_color(int32_t field) {
    bar_cfg_t c; bar_cfg_load(&c);
    switch (field) {
        case 0: return c.mini_bg;
        case 1: return c.mini_fg;
        case 2: return c.mini_ws_bg;
        case 3: return c.mini_ws_fg;
        case 4: return c.mini_ws_active_bg;
        default: return c.mini_ws_active_fg;
    }
}
int32_t sys_cfg_read_mini_height(void) { bar_cfg_t c; bar_cfg_load(&c); return c.mini_height; }
int32_t sys_cfg_read_mini_font_size(void) { bar_cfg_t c; bar_cfg_load(&c); return c.mini_font_size; }

/* ---- Custom Themes (~/.config/bar/themes/*.theme) ---- */
#define MAX_CTHEMES 24
typedef struct {
    char name[64];
    uint32_t cols[15];
} custom_theme_t;

static custom_theme_t g_cthemes[MAX_CTHEMES];
static int32_t g_ctheme_count = 0;
static char g_active_ctheme[64] = "";

static const char *g_theme_keys[15] = {
    "bg", "bg_alt", "surface", "hover", "border",
    "fg", "fg_bright", "fg_muted", "accent", "accent_fg",
    "launcher", "ok", "warn", "err", "info"
};

static uint32_t parse_hex_color(const char *s, uint32_t fallback) {
    if (!s) return fallback;
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '#') s++;
    if (strlen(s) < 6) return fallback;
    unsigned int rgb = 0;
    if (sscanf(s, "%6x", &rgb) != 1) return fallback;
    return (rgb << 8) | 0xFFu;
}

static void init_default_cols(uint32_t cols[15]) {
    uint32_t def[15] = {
        0x34312DFF, 0x2B2825FF, 0x3E3A35FF, 0x4B453BFF, 0x534B3DFF,
        0xDCD7BAFF, 0xF4EADAFF, 0x8B8276FF, 0xC4B28AFF, 0x252320FF,
        0xD8A657FF, 0xA3B18AFF, 0xD8A657FF, 0xC4746EFF, 0x8BA4B0FF
    };
    memcpy(cols, def, sizeof(def));
}

void sys_theme_scan(void) {
    g_ctheme_count = 0;
    bar_cfg_t c; bar_cfg_load(&c);
    snprintf(g_active_ctheme, sizeof(g_active_ctheme), "%s", c.custom_theme);
    const char *home = getenv("HOME");
    if (!home) return;
    char dir[256];
    snprintf(dir, sizeof(dir), "%s/.config/bar/themes", home);
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && g_ctheme_count < MAX_CTHEMES) {
        size_t len = strlen(de->d_name);
        if (len < 7 || strcmp(de->d_name + len - 6, ".theme") != 0) continue;
        char path[384];
        snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        custom_theme_t *ct = &g_cthemes[g_ctheme_count++];
        size_t nlen = len - 6;
        if (nlen >= sizeof(ct->name)) nlen = sizeof(ct->name) - 1;
        memcpy(ct->name, de->d_name, nlen);
        ct->name[nlen] = '\0';
        init_default_cols(ct->cols);
        char line[128];
        while (fgets(line, sizeof(line), f)) {
            char *nl = strpbrk(line, "\r\n"); if (nl) *nl = '\0';
            char *eq = strchr(line, '=');
            if (!eq) continue;
            *eq = '\0';
            for (int k = 0; k < 15; k++) {
                if (strcmp(line, g_theme_keys[k]) == 0) {
                    ct->cols[k] = parse_hex_color(eq + 1, ct->cols[k]);
                    break;
                }
            }
        }
        fclose(f);
    }
    closedir(d);
}

int32_t sys_theme_custom_count(void) { return g_ctheme_count; }
uint64_t sys_theme_custom_name(int32_t i) { return (i >= 0 && i < g_ctheme_count) ? (uint64_t)(uintptr_t)g_cthemes[i].name : 0; }
uint32_t sys_theme_custom_color(int32_t i, int32_t f) {
    if (i < 0 || i >= g_ctheme_count || f < 0 || f >= 15) return 0x34312DFF;
    return g_cthemes[i].cols[f];
}
uint64_t sys_theme_active_custom(void) {
    bar_cfg_t c; bar_cfg_load(&c);
    snprintf(g_active_ctheme, sizeof(g_active_ctheme), "%s", c.custom_theme);
    return (uint64_t)(uintptr_t)g_active_ctheme;
}
void sys_theme_select_custom(gs_str_t name) {
    bar_cfg_t c; bar_cfg_load(&c);
    c.theme_id = -1;
    gs_to_cstr(name, c.custom_theme, sizeof(c.custom_theme));
    bar_cfg_save(&c);
}
void sys_theme_save_custom(gs_str_t name,
    uint32_t bg, uint32_t bg_alt, uint32_t surface, uint32_t hover, uint32_t border,
    uint32_t fg, uint32_t fg_bright, uint32_t fg_muted, uint32_t accent, uint32_t accent_fg,
    uint32_t launcher, uint32_t ok, uint32_t warn, uint32_t err, uint32_t info) {
    const char *home = getenv("HOME");
    if (!home) return;
    char nbuf[64];
    gs_to_cstr(name, nbuf, sizeof(nbuf));
    if (!nbuf[0]) snprintf(nbuf, sizeof(nbuf), "custom");
    for (int i = 0; nbuf[i]; i++) {
        if (!isalnum((unsigned char)nbuf[i]) && nbuf[i] != '-' && nbuf[i] != '_') nbuf[i] = '-';
    }
    char dir1[256], dir2[256], path[384];
    snprintf(dir1, sizeof(dir1), "%s/.config/bar", home);
    mkdir(dir1, 0755);
    snprintf(dir2, sizeof(dir2), "%s/themes", dir1);
    mkdir(dir2, 0755);
    snprintf(path, sizeof(path), "%s/%s.theme", dir2, nbuf);
    uint32_t cols[15] = { bg, bg_alt, surface, hover, border, fg, fg_bright, fg_muted, accent, accent_fg, launcher, ok, warn, err, info };
    FILE *f = fopen(path, "w");
    if (f) {
        for (int k = 0; k < 15; k++) {
            fprintf(f, "%s=#%06X\n", g_theme_keys[k], (cols[k] >> 8) & 0xFFFFFFu);
        }
        fclose(f);
    }
    sys_theme_scan();
    bar_cfg_t c; bar_cfg_load(&c);
    c.theme_id = -1;
    snprintf(c.custom_theme, sizeof(c.custom_theme), "%s", nbuf);
    bar_cfg_save(&c);
}
void sys_theme_delete_custom(gs_str_t name) {
    const char *home = getenv("HOME");
    if (!home) return;
    char nbuf[64], path[384];
    gs_to_cstr(name, nbuf, sizeof(nbuf));
    if (!nbuf[0]) return;
    snprintf(path, sizeof(path), "%s/.config/bar/themes/%s.theme", home, nbuf);
    unlink(path);
    bar_cfg_t c; bar_cfg_load(&c);
    if (strcmp(c.custom_theme, nbuf) == 0) {
        c.theme_id = 0;
        c.custom_theme[0] = '\0';
        bar_cfg_save(&c);
    }
    sys_theme_scan();
}

static char *read_whole_file(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0 || sz > 2 * 1024 * 1024) { fclose(f); return NULL; }
    char *buf = malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t n = fread(buf, 1, (size_t)sz, f);
    buf[n] = '\0';
    fclose(f);
    if (out_len) *out_len = n;
    return buf;
}

static char *find_nontouch_device(char *txt, char **out_end) {
    char *dev = strstr(txt, "<device category=\"non-touch\">");
    if (!dev) return NULL;
    char *end = strstr(dev, "</device>");
    if (!end) return NULL;
    if (out_end) *out_end = end;
    return dev;
}

double sys_cfg_read_mouse_speed(void) {
    const char *home = getenv("HOME");
    if (!home) return 0.0;
    char path[256];
    snprintf(path, sizeof(path), "%s/.config/labwc/rc.xml", home);
    char *txt = read_whole_file(path, NULL);
    if (!txt) return 0.0;
    double spd = 0.0;
    char *dev_end = NULL;
    char *dev = find_nontouch_device(txt, &dev_end);
    char *p = dev ? strstr(dev, "<pointerSpeed>") : strstr(txt, "<pointerSpeed>");
    if (p && (!dev_end || p < dev_end)) spd = atof(p + 14);
    free(txt);
    return spd;
}

int32_t sys_cfg_read_mouse_accel(void) {
    const char *home = getenv("HOME");
    if (!home) return 0;
    char path[256];
    snprintf(path, sizeof(path), "%s/.config/labwc/rc.xml", home);
    char *txt = read_whole_file(path, NULL);
    if (!txt) return 0;
    int32_t flat = 0;
    char *dev_end = NULL;
    char *dev = find_nontouch_device(txt, &dev_end);
    char *p = dev ? strstr(dev, "<accelProfile>flat</accelProfile>") : strstr(txt, "<accelProfile>flat</accelProfile>");
    if (p && (!dev_end || p < dev_end)) flat = 1;
    free(txt);
    return flat;
}

void sys_cfg_write_mouse(double speed, int32_t accel) {
    const char *home = getenv("HOME");
    if (!home) return;
    if (speed < -1.0) speed = -1.0;
    if (speed > 1.0) speed = 1.0;
    char path[256], tmp[270];
    snprintf(path, sizeof(path), "%s/.config/labwc/rc.xml", home);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    char *txt = read_whole_file(path, NULL);
    if (!txt) return;

    const char *prof = accel ? "flat" : "adaptive";
    FILE *f = fopen(tmp, "w");
    if (!f) { free(txt); return; }

    char *dev_end = NULL;
    char *dev = find_nontouch_device(txt, &dev_end);
    char *ps = dev ? strstr(dev, "<pointerSpeed>") : NULL;
    char *pe = (ps && ps < dev_end) ? strstr(ps, "</pointerSpeed>") : NULL;
    char *as = dev ? strstr(dev, "<accelProfile>") : NULL;
    char *ae = (as && as < dev_end) ? strstr(as, "</accelProfile>") : NULL;

    if (ps && pe && pe < dev_end && as && ae && ae < dev_end) {
        const char *cur = txt;
        if (ps < as) {
            fwrite(cur, 1, (size_t)(ps - cur), f);
            fprintf(f, "<pointerSpeed>%.2f</pointerSpeed>", speed);
            cur = pe + 15;
            fwrite(cur, 1, (size_t)(as - cur), f);
            fprintf(f, "<accelProfile>%s</accelProfile>", prof);
            fputs(ae + 15, f);
        } else {
            fwrite(cur, 1, (size_t)(as - cur), f);
            fprintf(f, "<accelProfile>%s</accelProfile>", prof);
            cur = ae + 15;
            fwrite(cur, 1, (size_t)(ps - cur), f);
            fprintf(f, "<pointerSpeed>%.2f</pointerSpeed>", speed);
            fputs(pe + 15, f);
        }
    } else {
        char *end = strstr(txt, "</labwc_config>");
        if (end) {
            fwrite(txt, 1, (size_t)(end - txt), f);
            fprintf(f, "  <libinput><device category=\"non-touch\"><pointerSpeed>%.2f</pointerSpeed><accelProfile>%s</accelProfile></device></libinput>\n</labwc_config>\n", speed, prof);
        } else {
            fputs(txt, f);
        }
    }
    fclose(f);
    free(txt);
    rename(tmp, path);
    run_sync("labwc --reconfigure 2>/dev/null || true");
}

static char g_xkb_layout[64] = "us";
static char g_xkb_options[128] = "";

static void load_xkb_env(void) {
    g_xkb_layout[0] = '\0'; g_xkb_options[0] = '\0';
    const char *home = getenv("HOME");
    if (!home) return;
    char path[256];
    snprintf(path, sizeof(path), "%s/.config/labwc/environment", home);
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char *nl = strpbrk(line, "\r\n"); if (nl) *nl = '\0';
        if (strncmp(line, "XKB_DEFAULT_LAYOUT=", 19) == 0) snprintf(g_xkb_layout, sizeof(g_xkb_layout), "%s", line + 19);
        else if (strncmp(line, "XKB_DEFAULT_OPTIONS=", 20) == 0) snprintf(g_xkb_options, sizeof(g_xkb_options), "%s", line + 20);
    }
    fclose(f);
}

uint64_t sys_cfg_read_xkb_layout(void) { load_xkb_env(); return (uint64_t)(uintptr_t)g_xkb_layout; }
uint64_t sys_cfg_read_xkb_options(void) { load_xkb_env(); return (uint64_t)(uintptr_t)g_xkb_options; }

void sys_cfg_write_xkb(gs_str_t layout, gs_str_t options) {
    const char *home = getenv("HOME");
    if (!home) return;
    char lbuf[64], obuf[128], path[256], tmp[270];
    gs_to_cstr(layout, lbuf, sizeof(lbuf));
    gs_to_cstr(options, obuf, sizeof(obuf));
    snprintf(path, sizeof(path), "%s/.config/labwc/environment", home);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *in = fopen(path, "r");
    FILE *out = fopen(tmp, "w");
    if (!out) { if (in) fclose(in); return; }
    bool wrote_l = false, wrote_o = false;
    if (in) {
        char line[256];
        while (fgets(line, sizeof(line), in)) {
            if (strncmp(line, "XKB_DEFAULT_LAYOUT=", 19) == 0) {
                fprintf(out, "XKB_DEFAULT_LAYOUT=%s\n", lbuf);
                wrote_l = true;
            } else if (strncmp(line, "XKB_DEFAULT_OPTIONS=", 20) == 0) {
                fprintf(out, "XKB_DEFAULT_OPTIONS=%s\n", obuf);
                wrote_o = true;
            } else {
                fputs(line, out);
            }
        }
        fclose(in);
    }
    if (!wrote_l) fprintf(out, "XKB_DEFAULT_LAYOUT=%s\n", lbuf);
    if (!wrote_o) fprintf(out, "XKB_DEFAULT_OPTIONS=%s\n", obuf);
    fclose(out);
    rename(tmp, path);
    run_sync("labwc --reconfigure 2>/dev/null || true");
}

void sys_cfg_persist_display(gs_str_t name, int32_t w, int32_t h, int32_t refresh_mhz, double scale) {
    const char *home = getenv("HOME");
    if (!home) return;
    char nbuf[64], path[256], tmp[270];
    gs_to_cstr(name, nbuf, sizeof(nbuf));
    snprintf(path, sizeof(path), "%s/.config/labwc/autostart", home);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *in = fopen(path, "r");
    FILE *out = fopen(tmp, "w");
    if (!out) { if (in) fclose(in); return; }
    double hz = refresh_mhz / 1000.0;
    bool replaced = false;
    if (in) {
        char line[512];
        while (fgets(line, sizeof(line), in)) {
            if (!replaced && strstr(line, "wlr-randr") && strstr(line, "--output")) {
                fprintf(out, "wlr-randr --output %s --mode %dx%d@%.6fHz --scale %.2f\n",
                        nbuf, w, h, hz, scale);
                replaced = true;
            } else {
                fputs(line, out);
            }
        }
        fclose(in);
    }
    fclose(out);
    chmod(tmp, 0755);
    rename(tmp, path);
}

/* ---- Wallpapers ---- */
#define MAX_WALLS 32
static char g_wall_paths[MAX_WALLS][256];
static char g_wall_names[MAX_WALLS][96];
static int g_wall_count = 0;
static char g_wall_cur[256] = "";

static void scan_wall_dir(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && g_wall_count < MAX_WALLS) {
        if (de->d_name[0] == '.') continue;
        const char *ext = strrchr(de->d_name, '.');
        if (!ext) continue;
        if (strcasecmp(ext, ".jpg") != 0 && strcasecmp(ext, ".jpeg") != 0 &&
            strcasecmp(ext, ".png") != 0 && strcasecmp(ext, ".webp") != 0) continue;
        snprintf(g_wall_paths[g_wall_count], 256, "%s/%s", dir, de->d_name);
        snprintf(g_wall_names[g_wall_count], 96, "%s", de->d_name);
        g_wall_count++;
    }
    closedir(d);
}

void sys_wall_scan(void) {
    g_wall_count = 0;
    g_wall_cur[0] = '\0';
    const char *home = getenv("HOME");
    if (home) {
        char dir[256];
        snprintf(dir, sizeof(dir), "%s/.local/share/wallpapers", home);
        scan_wall_dir(dir);
        snprintf(dir, sizeof(dir), "%s/Pictures/Wallpapers", home);
        scan_wall_dir(dir);
        /* Read current wallpaper from labwc/autostart */
        char apath[256];
        snprintf(apath, sizeof(apath), "%s/.config/labwc/autostart", home);
        FILE *f = fopen(apath, "r");
        if (f) {
            char line[512];
            while (fgets(line, sizeof(line), f)) {
                char *p = strstr(line, "wallpaper=");
                if (p) {
                    p += 10;
                    if (*p == '"') p++;
                    char *e = strpbrk(p, "\"\r\n");
                    if (e) *e = '\0';
                    if (strncmp(p, "$HOME/", 6) == 0) snprintf(g_wall_cur, sizeof(g_wall_cur), "%s/%s", home, p + 6);
                    else snprintf(g_wall_cur, sizeof(g_wall_cur), "%s", p);
                    break;
                }
            }
            fclose(f);
        }
    }
    scan_wall_dir("/usr/share/backgrounds");
}

int32_t sys_wall_count(void) { return g_wall_count; }
uint64_t sys_wall_name(int32_t i) { return (i >= 0 && i < g_wall_count) ? (uint64_t)(uintptr_t)g_wall_names[i] : 0; }
uint64_t sys_wall_path(int32_t i) { return (i >= 0 && i < g_wall_count) ? (uint64_t)(uintptr_t)g_wall_paths[i] : 0; }
uint64_t sys_wall_current(void) { return (uint64_t)(uintptr_t)g_wall_cur; }

void sys_wall_apply(int32_t idx) {
    if (idx < 0 || idx >= g_wall_count) return;
    const char *wp = g_wall_paths[idx];
    snprintf(g_wall_cur, sizeof(g_wall_cur), "%s", wp);
    char cmd[360];
    snprintf(cmd, sizeof(cmd), "pkill -x swaybg 2>/dev/null; swaybg -i '%s' -m fill &", wp);
    spawn_sh(cmd);

    const char *home = getenv("HOME");
    if (!home) return;
    char path[256], tmp[270];
    snprintf(path, sizeof(path), "%s/.config/labwc/autostart", home);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *in = fopen(path, "r");
    FILE *out = fopen(tmp, "w");
    if (!out) { if (in) fclose(in); return; }
    if (in) {
        char line[512];
        while (fgets(line, sizeof(line), in)) {
            if (strncmp(line, "wallpaper=", 10) == 0) {
                fprintf(out, "wallpaper=\"%s\"\n", wp);
            } else {
                fputs(line, out);
            }
        }
        fclose(in);
    }
    fclose(out);
    chmod(tmp, 0755);
    rename(tmp, path);
}

/* ---- Keyboard Shortcuts from labwc/rc.xml ---- */
#define MAX_SHORTCUTS 40
static char g_sc_keys[MAX_SHORTCUTS][48];
static char g_sc_acts[MAX_SHORTCUTS][96];
static int g_sc_count = 0;

void sys_cfg_scan_shortcuts(void) {
    g_sc_count = 0;
    const char *home = getenv("HOME");
    if (!home) return;
    char path[256];
    snprintf(path, sizeof(path), "%s/.config/labwc/rc.xml", home);
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof(line), f) && g_sc_count < MAX_SHORTCUTS) {
        char *kb = strstr(line, "<keybind key=\"");
        if (!kb) continue;
        kb += 14;
        char *ke = strchr(kb, '"');
        if (!ke) continue;
        size_t kl = (size_t)(ke - kb);
        if (kl >= 48) kl = 47;
        memcpy(g_sc_keys[g_sc_count], kb, kl);
        g_sc_keys[g_sc_count][kl] = '\0';

        char *cmd = strstr(ke, "command=\"");
        char *act = strstr(ke, "action name=\"");
        if (cmd) {
            cmd += 9;
            char *ce = strchr(cmd, '"');
            size_t cl = ce ? (size_t)(ce - cmd) : 0;
            if (cl >= 96) cl = 95;
            memcpy(g_sc_acts[g_sc_count], cmd, cl);
            g_sc_acts[g_sc_count][cl] = '\0';
        } else if (act) {
            act += 13;
            char *ae = strchr(act, '"');
            size_t al = ae ? (size_t)(ae - act) : 0;
            if (al >= 96) al = 95;
            memcpy(g_sc_acts[g_sc_count], act, al);
            g_sc_acts[g_sc_count][al] = '\0';
        } else {
            snprintf(g_sc_acts[g_sc_count], 96, "Action");
        }
        g_sc_count++;
    }
    fclose(f);
}

int32_t sys_cfg_shortcut_count(void) { return g_sc_count; }
uint64_t sys_cfg_shortcut_key(int32_t i) { return (i >= 0 && i < g_sc_count) ? (uint64_t)(uintptr_t)g_sc_keys[i] : 0; }
uint64_t sys_cfg_shortcut_action(int32_t i) { return (i >= 0 && i < g_sc_count) ? (uint64_t)(uintptr_t)g_sc_acts[i] : 0; }

/* ---- System Tray: StatusNotifierWatcher + StatusNotifierItem (Session D-Bus) ---- */
#define MAX_TRAY_ITEMS 32
typedef struct {
    bool used;
    char service[128];
    char path[128];
    char menu_path[128];
    char label[64];
    int32_t icon_id;
} tray_item_t;

#define MAX_TMENU 32
typedef struct {
    int32_t id;
    char label[96];
    bool enabled;
    bool is_sep;
    int32_t checked; /* -1 = not toggle, 0 = unchecked, 1 = checked */
} tmenu_item_t;

static DBusConnection *g_sdbus = NULL;
static int g_sdbus_fd = -1;
static tray_item_t g_tray[MAX_TRAY_ITEMS];
static bool g_tray_dirty = false;
static tmenu_item_t g_tmenu[MAX_TMENU];
static int32_t g_tmenu_count = 0;

static dbus_bool_t sdbus_watch_add(DBusWatch *w, void *d) {
    (void)d;
    if (dbus_watch_get_enabled(w) && (dbus_watch_get_flags(w) & DBUS_WATCH_READABLE)) {
        g_sdbus_fd = dbus_watch_get_unix_fd(w);
    }
    return TRUE;
}
static void sdbus_watch_noop(DBusWatch *w, void *d) { (void)w; (void)d; }

static void sni_get_str_prop(const char *svc, const char *path, const char *prop, char *out, size_t cap) {
    out[0] = '\0';
    if (!g_sdbus) return;
    const char *iface = "org.kde.StatusNotifierItem";
    DBusMessage *msg = dbus_message_new_method_call(svc, path, "org.freedesktop.DBus.Properties", "Get");
    if (!msg) return;
    dbus_message_append_args(msg, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID);
    DBusError err; dbus_error_init(&err);
    DBusMessage *rep = dbus_connection_send_with_reply_and_block(g_sdbus, msg, 150, &err);
    dbus_message_unref(msg);
    dbus_error_free(&err);
    if (!rep) return;
    DBusMessageIter it, var;
    if (dbus_message_iter_init(rep, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_VARIANT) {
        dbus_message_iter_recurse(&it, &var);
        int vt = dbus_message_iter_get_arg_type(&var);
        if (vt == DBUS_TYPE_STRING || vt == DBUS_TYPE_OBJECT_PATH) {
            const char *s = NULL;
            dbus_message_iter_get_basic(&var, &s);
            if (s && s[0]) snprintf(out, cap, "%s", s);
        }
    }
    dbus_message_unref(rep);
}

static int32_t sni_load_icon_pixmap(const char *svc, const char *path, const char *key) {
    if (!g_sdbus) return -1;
    const char *iface = "org.kde.StatusNotifierItem";
    const char *prop = "IconPixmap";
    DBusMessage *msg = dbus_message_new_method_call(svc, path, "org.freedesktop.DBus.Properties", "Get");
    if (!msg) return -1;
    dbus_message_append_args(msg, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID);
    DBusError err; dbus_error_init(&err);
    DBusMessage *rep = dbus_connection_send_with_reply_and_block(g_sdbus, msg, 180, &err);
    dbus_message_unref(msg);
    dbus_error_free(&err);
    if (!rep) return -1;

    int32_t icon_id = -1;
    DBusMessageIter it, var, arr;
    if (dbus_message_iter_init(rep, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_VARIANT) {
        dbus_message_iter_recurse(&it, &var);
        if (dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_ARRAY) {
            dbus_message_iter_recurse(&var, &arr);
            int best_w = 0, best_h = 0;
            const uint8_t *best_data = NULL;
            while (dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_STRUCT) {
                DBusMessageIter st, bytes;
                dbus_message_iter_recurse(&arr, &st);
                dbus_int32_t pw = 0, ph = 0;
                if (dbus_message_iter_get_arg_type(&st) == DBUS_TYPE_INT32) {
                    dbus_message_iter_get_basic(&st, &pw);
                    if (dbus_message_iter_next(&st) && dbus_message_iter_get_arg_type(&st) == DBUS_TYPE_INT32) {
                        dbus_message_iter_get_basic(&st, &ph);
                        if (dbus_message_iter_next(&st) && dbus_message_iter_get_arg_type(&st) == DBUS_TYPE_ARRAY) {
                            dbus_message_iter_recurse(&st, &bytes);
                            const uint8_t *raw = NULL;
                            int nbytes = 0;
                            dbus_message_iter_get_fixed_array(&bytes, &raw, &nbytes);
                            if (raw && pw > 0 && ph > 0 && nbytes == pw * ph * 4) {
                                if (!best_data || (pw >= 16 && (best_w < 16 || pw < best_w))) {
                                    best_w = pw; best_h = ph; best_data = raw;
                                }
                            }
                        }
                    }
                }
                dbus_message_iter_next(&arr);
            }
            if (best_data) {
                icon_id = wl_icon_register_argb_be(key, best_data, best_w, best_h);
            }
        }
    }
    dbus_message_unref(rep);
    return icon_id;
}

static void tray_register_item(const char *sender, const char *arg) {
    char svc[128] = "", path[128] = "/StatusNotifierItem";
    if (arg && arg[0] == '/') {
        snprintf(svc, sizeof(svc), "%s", sender ? sender : "");
        snprintf(path, sizeof(path), "%s", arg);
    } else if (arg && arg[0]) {
        snprintf(svc, sizeof(svc), "%s", arg);
    } else if (sender) {
        snprintf(svc, sizeof(svc), "%s", sender);
    }
    if (!svc[0]) return;

    /* Avoid duplicates */
    int slot = -1;
    for (int i = 0; i < MAX_TRAY_ITEMS; i++) {
        if (g_tray[i].used && strcmp(g_tray[i].service, svc) == 0 && strcmp(g_tray[i].path, path) == 0) {
            slot = i;
            break;
        }
        if (!g_tray[i].used && slot < 0) slot = i;
    }
    if (slot < 0) return;

    tray_item_t *ti = &g_tray[slot];
    ti->used = true;
    snprintf(ti->service, sizeof(ti->service), "%s", svc);
    snprintf(ti->path, sizeof(ti->path), "%s", path);
    sni_get_str_prop(svc, path, "Menu", ti->menu_path, sizeof(ti->menu_path));

    char lbl[64] = "";
    sni_get_str_prop(svc, path, "Title", lbl, sizeof(lbl));
    if (!lbl[0]) sni_get_str_prop(svc, path, "Id", lbl, sizeof(lbl));
    if (!lbl[0]) sni_get_str_prop(svc, path, "IconName", lbl, sizeof(lbl));
    if (!lbl[0]) {
        const char *slash = strrchr(path, '/');
        snprintf(lbl, sizeof(lbl), "%s", (slash && slash[1]) ? slash + 1 : "Tray");
    }
    /* Strip common suffixes like _status_icon_1, -tray, trailing digits */
    char *cut = strstr(lbl, "_status_icon");
    if (cut && cut > lbl) *cut = '\0';
    cut = strstr(lbl, "-status-icon");
    if (cut && cut > lbl) *cut = '\0';
    size_t ll = strlen(lbl);
    while (ll > 2 && (isdigit((unsigned char)lbl[ll - 1]) || lbl[ll - 1] == '_' || lbl[ll - 1] == '-')) {
        lbl[--ll] = '\0';
    }
    for (size_t k = 0; k < ll; k++) if (lbl[k] == '_' || lbl[k] == '-') lbl[k] = ' ';
    /* Capitalize first letter */
    if (lbl[0] >= 'a' && lbl[0] <= 'z') lbl[0] = (char)(lbl[0] - 32);
    snprintf(ti->label, sizeof(ti->label), "%s", lbl);

    /* Load tray icon: IconName PNG -> IconPixmap ARGB -> label PNG */
    ti->icon_id = -1;
    char iname[96] = "", ipath[160] = "";
    sni_get_str_prop(svc, path, "IconName", iname, sizeof(iname));
    sni_get_str_prop(svc, path, "IconThemePath", ipath, sizeof(ipath));
    if (ipath[0] && iname[0]) {
        char fullp[280];
        snprintf(fullp, sizeof(fullp), "%s/%s.png", ipath, iname);
        ti->icon_id = wl_icon_load_cstr(fullp);
    }
    if (ti->icon_id < 0 && iname[0]) ti->icon_id = wl_icon_load_cstr(iname);
    if (ti->icon_id < 0) {
        char pkey[96];
        snprintf(pkey, sizeof(pkey), "sni:%s", lbl);
        ti->icon_id = sni_load_icon_pixmap(svc, path, pkey);
    }
    if (ti->icon_id < 0) ti->icon_id = wl_icon_load_cstr(lbl);
    g_tray_dirty = true;

    /* Emit StatusNotifierItemRegistered signal */
    char full[260];
    snprintf(full, sizeof(full), "%s%s", svc, path);
    const char *fp = full;
    DBusMessage *sig = dbus_message_new_signal("/StatusNotifierWatcher",
        "org.kde.StatusNotifierWatcher", "StatusNotifierItemRegistered");
    if (sig) {
        dbus_message_append_args(sig, DBUS_TYPE_STRING, &fp, DBUS_TYPE_INVALID);
        dbus_connection_send(g_sdbus, sig, NULL);
        dbus_message_unref(sig);
    }
}

static void tray_remove_service(const char *svc) {
    if (!svc || !svc[0]) return;
    for (int i = 0; i < MAX_TRAY_ITEMS; i++) {
        if (g_tray[i].used && strcmp(g_tray[i].service, svc) == 0) {
            char full[260];
            snprintf(full, sizeof(full), "%s%s", g_tray[i].service, g_tray[i].path);
            const char *fp = full;
            memset(&g_tray[i], 0, sizeof(g_tray[i]));
            g_tray_dirty = true;
            DBusMessage *sig = dbus_message_new_signal("/StatusNotifierWatcher",
                "org.kde.StatusNotifierWatcher", "StatusNotifierItemUnregistered");
            if (sig) {
                dbus_message_append_args(sig, DBUS_TYPE_STRING, &fp, DBUS_TYPE_INVALID);
                dbus_connection_send(g_sdbus, sig, NULL);
                dbus_message_unref(sig);
            }
        }
    }
}

static const char *g_sni_introspect_xml =
    "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\"\n"
    "\"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n"
    "<node>\n"
    "  <interface name=\"org.kde.StatusNotifierWatcher\">\n"
    "    <method name=\"RegisterStatusNotifierItem\"><arg name=\"service\" type=\"s\" direction=\"in\"/></method>\n"
    "    <method name=\"RegisterStatusNotifierHost\"><arg name=\"service\" type=\"s\" direction=\"in\"/></method>\n"
    "    <property name=\"RegisteredStatusNotifierItems\" type=\"as\" access=\"read\"/>\n"
    "    <property name=\"IsStatusNotifierHostRegistered\" type=\"b\" access=\"read\"/>\n"
    "    <property name=\"ProtocolVersion\" type=\"i\" access=\"read\"/>\n"
    "    <signal name=\"StatusNotifierItemRegistered\"><arg type=\"s\"/></signal>\n"
    "    <signal name=\"StatusNotifierItemUnregistered\"><arg type=\"s\"/></signal>\n"
    "    <signal name=\"StatusNotifierHostRegistered\"/>\n"
    "  </interface>\n"
    "  <interface name=\"org.freedesktop.DBus.Properties\">\n"
    "    <method name=\"Get\"><arg name=\"interface\" type=\"s\" direction=\"in\"/><arg name=\"prop\" type=\"s\" direction=\"in\"/><arg name=\"value\" type=\"v\" direction=\"out\"/></method>\n"
    "    <method name=\"GetAll\"><arg name=\"interface\" type=\"s\" direction=\"in\"/><arg name=\"props\" type=\"a{sv}\" direction=\"out\"/></method>\n"
    "  </interface>\n"
    "</node>\n";

static void append_items_array(DBusMessageIter *it) {
    DBusMessageIter arr;
    dbus_message_iter_open_container(it, DBUS_TYPE_ARRAY, "s", &arr);
    for (int i = 0; i < MAX_TRAY_ITEMS; i++) {
        if (g_tray[i].used) {
            char full[260];
            snprintf(full, sizeof(full), "%s%s", g_tray[i].service, g_tray[i].path);
            const char *fp = full;
            dbus_message_iter_append_basic(&arr, DBUS_TYPE_STRING, &fp);
        }
    }
    dbus_message_iter_close_container(it, &arr);
}

static DBusHandlerResult sni_watcher_handler(DBusConnection *conn, DBusMessage *msg, void *data) {
    (void)data;
    const char *iface = dbus_message_get_interface(msg);
    const char *member = dbus_message_get_member(msg);
    if (!member) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;

    if (iface && strcmp(iface, "org.freedesktop.DBus.Introspectable") == 0 && strcmp(member, "Introspect") == 0) {
        DBusMessage *rep = dbus_message_new_method_return(msg);
        if (rep) {
            dbus_message_append_args(rep, DBUS_TYPE_STRING, &g_sni_introspect_xml, DBUS_TYPE_INVALID);
            dbus_connection_send(conn, rep, NULL);
            dbus_message_unref(rep);
        }
        return DBUS_HANDLER_RESULT_HANDLED;
    }

    if (strcmp(member, "RegisterStatusNotifierItem") == 0) {
        const char *arg = NULL;
        dbus_message_get_args(msg, NULL, DBUS_TYPE_STRING, &arg, DBUS_TYPE_INVALID);
        tray_register_item(dbus_message_get_sender(msg), arg);
        DBusMessage *rep = dbus_message_new_method_return(msg);
        if (rep) { dbus_connection_send(conn, rep, NULL); dbus_message_unref(rep); }
        return DBUS_HANDLER_RESULT_HANDLED;
    }

    if (strcmp(member, "RegisterStatusNotifierHost") == 0) {
        DBusMessage *rep = dbus_message_new_method_return(msg);
        if (rep) { dbus_connection_send(conn, rep, NULL); dbus_message_unref(rep); }
        return DBUS_HANDLER_RESULT_HANDLED;
    }

    if (iface && strcmp(iface, "org.freedesktop.DBus.Properties") == 0 && strcmp(member, "Get") == 0) {
        const char *pi = NULL, *pn = NULL;
        if (dbus_message_get_args(msg, NULL, DBUS_TYPE_STRING, &pi, DBUS_TYPE_STRING, &pn, DBUS_TYPE_INVALID) && pn) {
            DBusMessage *rep = dbus_message_new_method_return(msg);
            if (rep) {
                DBusMessageIter it, var;
                dbus_message_iter_init_append(rep, &it);
                if (strcmp(pn, "IsStatusNotifierHostRegistered") == 0) {
                    dbus_bool_t b = TRUE;
                    dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "b", &var);
                    dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b);
                    dbus_message_iter_close_container(&it, &var);
                } else if (strcmp(pn, "ProtocolVersion") == 0) {
                    dbus_int32_t v = 0;
                    dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "i", &var);
                    dbus_message_iter_append_basic(&var, DBUS_TYPE_INT32, &v);
                    dbus_message_iter_close_container(&it, &var);
                } else if (strcmp(pn, "RegisteredStatusNotifierItems") == 0) {
                    dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "as", &var);
                    append_items_array(&var);
                    dbus_message_iter_close_container(&it, &var);
                }
                dbus_connection_send(conn, rep, NULL);
                dbus_message_unref(rep);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
    }

    if (iface && strcmp(iface, "org.freedesktop.DBus.Properties") == 0 && strcmp(member, "GetAll") == 0) {
        DBusMessage *rep = dbus_message_new_method_return(msg);
        if (rep) {
            DBusMessageIter it, dict, ent, var;
            dbus_message_iter_init_append(rep, &it);
            dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);
            const char *k1 = "IsStatusNotifierHostRegistered";
            dbus_bool_t b = TRUE;
            dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &ent);
            dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &k1);
            dbus_message_iter_open_container(&ent, DBUS_TYPE_VARIANT, "b", &var);
            dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b);
            dbus_message_iter_close_container(&ent, &var);
            dbus_message_iter_close_container(&dict, &ent);

            const char *k2 = "ProtocolVersion";
            dbus_int32_t v = 0;
            dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &ent);
            dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &k2);
            dbus_message_iter_open_container(&ent, DBUS_TYPE_VARIANT, "i", &var);
            dbus_message_iter_append_basic(&var, DBUS_TYPE_INT32, &v);
            dbus_message_iter_close_container(&ent, &var);
            dbus_message_iter_close_container(&dict, &ent);

            const char *k3 = "RegisteredStatusNotifierItems";
            dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &ent);
            dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &k3);
            dbus_message_iter_open_container(&ent, DBUS_TYPE_VARIANT, "as", &var);
            append_items_array(&var);
            dbus_message_iter_close_container(&ent, &var);
            dbus_message_iter_close_container(&dict, &ent);

            dbus_message_iter_close_container(&it, &dict);
            dbus_connection_send(conn, rep, NULL);
            dbus_message_unref(rep);
        }
        return DBUS_HANDLER_RESULT_HANDLED;
    }

    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

static DBusHandlerResult sdbus_filter(DBusConnection *conn, DBusMessage *msg, void *data) {
    (void)conn; (void)data;
    if (dbus_message_is_signal(msg, "org.freedesktop.DBus", "NameOwnerChanged")) {
        const char *name = NULL, *old_o = NULL, *new_o = NULL;
        if (dbus_message_get_args(msg, NULL, DBUS_TYPE_STRING, &name, DBUS_TYPE_STRING, &old_o, DBUS_TYPE_STRING, &new_o, DBUS_TYPE_INVALID)) {
            if (name && old_o && old_o[0] && (!new_o || !new_o[0])) {
                tray_remove_service(name);
            }
        }
    }
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

static const DBusObjectPathVTable g_sni_vtable = {
    .unregister_function = NULL,
    .message_function = sni_watcher_handler,
};

int32_t sys_tray_init(void) {
    memset(g_tray, 0, sizeof(g_tray));
    DBusError err;
    dbus_error_init(&err);
    g_sdbus = dbus_bus_get(DBUS_BUS_SESSION, &err);
    if (dbus_error_is_set(&err) || !g_sdbus) {
        dbus_error_free(&err);
        return -1;
    }
    dbus_connection_set_exit_on_disconnect(g_sdbus, FALSE);
    dbus_connection_set_watch_functions(g_sdbus, sdbus_watch_add, sdbus_watch_noop, sdbus_watch_noop, NULL, NULL);

    dbus_bus_request_name(g_sdbus, "org.kde.StatusNotifierWatcher", DBUS_NAME_FLAG_REPLACE_EXISTING, &err);
    dbus_error_free(&err);
    dbus_bus_request_name(g_sdbus, "org.freedesktop.StatusNotifierWatcher", DBUS_NAME_FLAG_REPLACE_EXISTING, &err);
    dbus_error_free(&err);
    char host_name[64];
    snprintf(host_name, sizeof(host_name), "org.kde.StatusNotifierHost-%d", (int)getpid());
    dbus_bus_request_name(g_sdbus, host_name, 0, &err);
    dbus_error_free(&err);

    dbus_connection_register_object_path(g_sdbus, "/StatusNotifierWatcher", &g_sni_vtable, NULL);
    dbus_connection_add_filter(g_sdbus, sdbus_filter, NULL, NULL);
    dbus_bus_add_match(g_sdbus, "type='signal',sender='org.freedesktop.DBus',member='NameOwnerChanged'", &err);
    dbus_error_free(&err);

    /* Announce host registered so any waiting apps register immediately */
    DBusMessage *sig = dbus_message_new_signal("/StatusNotifierWatcher",
        "org.kde.StatusNotifierWatcher", "StatusNotifierHostRegistered");
    if (sig) { dbus_connection_send(g_sdbus, sig, NULL); dbus_message_unref(sig); }
    dbus_connection_flush(g_sdbus);
    return g_sdbus_fd;
}

void sys_tray_shutdown(void) {
    if (g_sdbus) { dbus_connection_unref(g_sdbus); g_sdbus = NULL; }
    g_sdbus_fd = -1;
}

bool sys_tray_dispatch(void) {
    if (!g_sdbus) return false;
    g_tray_dirty = false;
    dbus_connection_read_write(g_sdbus, 0);
    while (dbus_connection_dispatch(g_sdbus) == DBUS_DISPATCH_DATA_REMAINS) {}
    dbus_connection_flush(g_sdbus);
    return g_tray_dirty;
}

static tray_item_t *get_nth_tray(int32_t idx) {
    int n = 0;
    for (int i = 0; i < MAX_TRAY_ITEMS; i++) {
        if (g_tray[i].used) {
            if (n == idx) return &g_tray[i];
            n++;
        }
    }
    return NULL;
}

int32_t sys_tray_count(void) {
    int n = 0;
    for (int i = 0; i < MAX_TRAY_ITEMS; i++) if (g_tray[i].used) n++;
    return n;
}

uint64_t sys_tray_label(int32_t idx) {
    tray_item_t *ti = get_nth_tray(idx);
    return ti ? (uint64_t)(uintptr_t)ti->label : 0;
}

int32_t sys_tray_icon(int32_t idx) {
    tray_item_t *ti = get_nth_tray(idx);
    return ti ? ti->icon_id : -1;
}

void sys_tray_click(int32_t idx, int32_t x, int32_t y, int32_t btn) {
    tray_item_t *ti = get_nth_tray(idx);
    if (!g_sdbus || !ti) return;
    const char *method = "Activate";
    if (btn == BTN_RIGHT) method = "ContextMenu";
    else if (btn == BTN_MIDDLE) method = "SecondaryActivate";
    DBusMessage *msg = dbus_message_new_method_call(ti->service, ti->path, "org.kde.StatusNotifierItem", method);
    if (!msg) return;
    dbus_int32_t ix = x, iy = y;
    dbus_message_append_args(msg, DBUS_TYPE_INT32, &ix, DBUS_TYPE_INT32, &iy, DBUS_TYPE_INVALID);
    dbus_connection_send(g_sdbus, msg, NULL);
    dbus_connection_flush(g_sdbus);
    dbus_message_unref(msg);
}

static void strip_mnemonics(const char *src, char *dst, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; src[i] && o + 1 < cap; i++) {
        if (src[i] == '_') {
            if (src[i + 1] == '_') { dst[o++] = '_'; i++; }
            continue;
        }
        dst[o++] = src[i];
    }
    dst[o] = '\0';
}

int32_t sys_tray_menu_load(int32_t tray_idx) {
    g_tmenu_count = 0;
    tray_item_t *ti = get_nth_tray(tray_idx);
    if (!g_sdbus || !ti) return 0;
    if (!ti->menu_path[0]) {
        sni_get_str_prop(ti->service, ti->path, "Menu", ti->menu_path, sizeof(ti->menu_path));
    }
    if (!ti->menu_path[0]) return 0;

    /* Notify app we're about to show the menu so it refreshes visibility */
    DBusMessage *ab = dbus_message_new_method_call(ti->service, ti->menu_path,
        "com.canonical.dbusmenu", "AboutToShow");
    if (ab) {
        dbus_int32_t root_id = 0;
        dbus_message_append_args(ab, DBUS_TYPE_INT32, &root_id, DBUS_TYPE_INVALID);
        DBusError e0; dbus_error_init(&e0);
        DBusMessage *r0 = dbus_connection_send_with_reply_and_block(g_sdbus, ab, 150, &e0);
        dbus_message_unref(ab);
        dbus_error_free(&e0);
        if (r0) dbus_message_unref(r0);
    }

    /* Call GetLayout(0, 1, ["label","enabled","visible","type","toggle-state","toggle-type"]) */
    DBusMessage *msg = dbus_message_new_method_call(ti->service, ti->menu_path,
        "com.canonical.dbusmenu", "GetLayout");
    if (!msg) return 0;
    DBusMessageIter args, parr;
    dbus_message_iter_init_append(msg, &args);
    dbus_int32_t parent_id = 0, depth = 1;
    dbus_message_iter_append_basic(&args, DBUS_TYPE_INT32, &parent_id);
    dbus_message_iter_append_basic(&args, DBUS_TYPE_INT32, &depth);
    dbus_message_iter_open_container(&args, DBUS_TYPE_ARRAY, "s", &parr);
    const char *pnames[] = { "label", "enabled", "visible", "type", "toggle-state", "toggle-type" };
    for (int i = 0; i < 6; i++) dbus_message_iter_append_basic(&parr, DBUS_TYPE_STRING, &pnames[i]);
    dbus_message_iter_close_container(&args, &parr);

    DBusError err; dbus_error_init(&err);
    DBusMessage *rep = dbus_connection_send_with_reply_and_block(g_sdbus, msg, 300, &err);
    dbus_message_unref(msg);
    dbus_error_free(&err);
    if (!rep) return 0;

    /* Reply: u (i a{sv} av) */
    DBusMessageIter it, root_st, children;
    if (dbus_message_iter_init(rep, &it) && dbus_message_iter_next(&it) &&
        dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_STRUCT) {
        dbus_message_iter_recurse(&it, &root_st);
        /* skip root id and root props */
        if (dbus_message_iter_next(&root_st) && dbus_message_iter_next(&root_st) &&
            dbus_message_iter_get_arg_type(&root_st) == DBUS_TYPE_ARRAY) {
            dbus_message_iter_recurse(&root_st, &children);
            while (dbus_message_iter_get_arg_type(&children) == DBUS_TYPE_VARIANT && g_tmenu_count < MAX_TMENU) {
                DBusMessageIter cvar, cst, props;
                dbus_message_iter_recurse(&children, &cvar);
                if (dbus_message_iter_get_arg_type(&cvar) == DBUS_TYPE_STRUCT) {
                    dbus_message_iter_recurse(&cvar, &cst);
                    dbus_int32_t cid = 0;
                    if (dbus_message_iter_get_arg_type(&cst) == DBUS_TYPE_INT32) {
                        dbus_message_iter_get_basic(&cst, &cid);
                    }
                    bool visible = true, enabled = true, is_sep = false;
                    int32_t checked = -1;
                    bool has_toggle = false;
                    char label[96] = "";
                    if (dbus_message_iter_next(&cst) && dbus_message_iter_get_arg_type(&cst) == DBUS_TYPE_ARRAY) {
                        dbus_message_iter_recurse(&cst, &props);
                        while (dbus_message_iter_get_arg_type(&props) == DBUS_TYPE_DICT_ENTRY) {
                            DBusMessageIter ent, val;
                            const char *k = NULL;
                            dbus_message_iter_recurse(&props, &ent);
                            dbus_message_iter_get_basic(&ent, &k);
                            if (k && dbus_message_iter_next(&ent) && dbus_message_iter_get_arg_type(&ent) == DBUS_TYPE_VARIANT) {
                                dbus_message_iter_recurse(&ent, &val);
                                int vt = dbus_message_iter_get_arg_type(&val);
                                if (strcmp(k, "visible") == 0 && vt == DBUS_TYPE_BOOLEAN) {
                                    dbus_bool_t b = TRUE; dbus_message_iter_get_basic(&val, &b);
                                    visible = (b != 0);
                                } else if (strcmp(k, "enabled") == 0 && vt == DBUS_TYPE_BOOLEAN) {
                                    dbus_bool_t b = TRUE; dbus_message_iter_get_basic(&val, &b);
                                    enabled = (b != 0);
                                } else if (strcmp(k, "label") == 0 && vt == DBUS_TYPE_STRING) {
                                    const char *s = NULL; dbus_message_iter_get_basic(&val, &s);
                                    if (s) strip_mnemonics(s, label, sizeof(label));
                                } else if (strcmp(k, "type") == 0 && vt == DBUS_TYPE_STRING) {
                                    const char *s = NULL; dbus_message_iter_get_basic(&val, &s);
                                    if (s && strcmp(s, "separator") == 0) is_sep = true;
                                } else if (strcmp(k, "toggle-type") == 0 && vt == DBUS_TYPE_STRING) {
                                    const char *s = NULL; dbus_message_iter_get_basic(&val, &s);
                                    if (s && s[0]) has_toggle = true;
                                } else if (strcmp(k, "toggle-state") == 0 && vt == DBUS_TYPE_INT32) {
                                    dbus_int32_t ts = 0; dbus_message_iter_get_basic(&val, &ts);
                                    checked = ts;
                                }
                            }
                            dbus_message_iter_next(&props);
                        }
                    }
                    if (visible && (is_sep || label[0])) {
                        /* Avoid leading or double separators */
                        if (is_sep && (g_tmenu_count == 0 || g_tmenu[g_tmenu_count - 1].is_sep)) {
                            /* skip */
                        } else {
                            tmenu_item_t *mi = &g_tmenu[g_tmenu_count++];
                            mi->id = cid;
                            snprintf(mi->label, sizeof(mi->label), "%s", label);
                            mi->enabled = enabled;
                            mi->is_sep = is_sep;
                            mi->checked = has_toggle ? (checked == 1 ? 1 : 0) : -1;
                        }
                    }
                }
                dbus_message_iter_next(&children);
            }
        }
    }
    dbus_message_unref(rep);
    /* Trim trailing separator */
    while (g_tmenu_count > 0 && g_tmenu[g_tmenu_count - 1].is_sep) g_tmenu_count--;
    return g_tmenu_count;
}

int32_t sys_tray_menu_count(void) { return g_tmenu_count; }
uint64_t sys_tray_menu_label(int32_t i) { return (i >= 0 && i < g_tmenu_count) ? (uint64_t)(uintptr_t)g_tmenu[i].label : 0; }
bool sys_tray_menu_enabled(int32_t i) { return (i >= 0 && i < g_tmenu_count) ? g_tmenu[i].enabled : false; }
bool sys_tray_menu_is_sep(int32_t i) { return (i >= 0 && i < g_tmenu_count) ? g_tmenu[i].is_sep : false; }
int32_t sys_tray_menu_checked(int32_t i) { return (i >= 0 && i < g_tmenu_count) ? g_tmenu[i].checked : -1; }

void sys_tray_menu_activate(int32_t tray_idx, int32_t menu_idx) {
    tray_item_t *ti = get_nth_tray(tray_idx);
    if (!g_sdbus || !ti || !ti->menu_path[0]) return;
    if (menu_idx < 0 || menu_idx >= g_tmenu_count) return;
    DBusMessage *msg = dbus_message_new_method_call(ti->service, ti->menu_path,
        "com.canonical.dbusmenu", "Event");
    if (!msg) return;
    DBusMessageIter it, var;
    dbus_message_iter_init_append(msg, &it);
    dbus_int32_t id = g_tmenu[menu_idx].id;
    const char *ev = "clicked";
    const char *empty = "";
    dbus_uint32_t ts = (dbus_uint32_t)time(NULL);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &id);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &ev);
    dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "s", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &empty);
    dbus_message_iter_close_container(&it, &var);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_UINT32, &ts);
    dbus_connection_send(g_sdbus, msg, NULL);
    dbus_connection_flush(g_sdbus);
    dbus_message_unref(msg);
}
