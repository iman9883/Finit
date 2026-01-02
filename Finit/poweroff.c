/* poweroff.c – wait for remount success, 10 s windows */
#define _GNU_SOURCE
#include <sys/reboot.h>
#include <sys/mount.h>
#include <sys/wait.h>
#include <unistd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <linux/reboot.h>
#include <string.h>

static pid_t splash_pid = 0;
static pid_t ctl_pid    = 0;

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
}

static void start_splash(const char *dir, const char *msg, int idx)
{
    if (splash_pid) { kill(splash_pid, SIGKILL); splash_pid = 0; }
    if (ctl_pid)    { kill(ctl_pid, SIGKILL);    ctl_pid = 0;    }

    char splash_path[256], ctl_path[256], ctl_arg[32];
    snprintf(splash_path, sizeof(splash_path), "%s/splash", dir);
    snprintf(ctl_path,   sizeof(ctl_path),   "%s/splashctl", dir);
    snprintf(ctl_arg,    sizeof(ctl_arg),    "%d", idx);

    splash_pid = fork();
    if (splash_pid == 0) {
        execl(splash_path, splash_path, NULL);
        _exit(127);
    }
    ctl_pid = fork();
    if (ctl_pid == 0) {
        execl(ctl_path, ctl_path, ctl_arg, msg, NULL);
        _exit(127);
    }
}

static void kill_splash(void)
{
    if (splash_pid) { kill(splash_pid, SIGKILL); splash_pid = 0; }
    if (ctl_pid)    { kill(ctl_pid, SIGKILL);    ctl_pid = 0;    }
}

static void kill_all(void)
{
    pid_t me = getpid();
    for (pid_t p = 3; p <= 32768; ++p) // skip pid 1 and 2
        if (p != me) kill(p, SIGTERM);
    usleep(200000);
    for (pid_t p = 3; p <= 32768; ++p) // skip pid 1 and 2
        if (p != me) kill(p, SIGKILL);
}

static int remount_ro(void)
{
    FILE *f = fopen("/proc/mounts", "r");
    if (!f) return -1;
    char line[512], dev[256], dir[256], fs[64], opts[256];
    int ok = 0;
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "%255s %255s %63s %255s", dev, dir, fs, opts) != 4)
            continue;
        if (strstr(dir, "/proc") || strstr(dir, "/sys") ||
            strstr(dir, "/dev")  || strstr(dir, "/run"))
            continue;
        if (mount(dev, dir, fs, MS_REMOUNT|MS_RDONLY, NULL) == 0)
            ++ok;
    }
    fclose(f);
    return ok ? 0 : -1;
}

static void force_poweroff(void)
{
    reboot(LINUX_REBOOT_CMD_POWER_OFF);
    _exit(0);
}

/* ------------------------------------------------------------------ */
int main(void)
{
    if (geteuid() != 0) {
        fprintf(stderr, "Error: Need root privileges\n");
        return 1;
    }

    /* step 0: background ourselves */
    if (fork() != 0) return 0;
    setsid();
    if (fork() != 0) _exit(0);

    /* step 1: kill processes & sync */
    kill_all();
    sync();

    /* --- main loop: keep trying remount until success --------------- */
    long long t0 = now_ms();
    int ro_ok = -1;

    while (ro_ok < 0) {
        long long lap_start = now_ms();

        /* try remount once */
        ro_ok = remount_ro();

        /* success? → leave loop immediately */
        if (ro_ok == 0) break;

        /* decide which splash to show based on elapsed time */
        long long elapsed = lap_start - t0;

        if (elapsed < 10000) {                       /* 0-10 s */
            start_splash("/system/shutdown/splash/save-changes",
                         "save changes", 1);
        } else if (elapsed < 20000) {                /* 10-20 s */
            start_splash("/system/shutdown/splash/please-wait",
                         "pls wait", 2);
        } else if (elapsed < 30000) {                /* 20-30 s */
            start_splash("/system/shutdown/splash/need-more-time",
                         "more time", 3);
        } else if (elapsed < 40000) {                /* 30-40 s */
            start_splash("/system/shutdown/splash/something-wrong",
                         "something wrong", 4);
        } else if (elapsed < 7*60*1000LL) {          /* 40 s – 7 min */
            start_splash("/system/shutdown/splash/storage-slow",
                         "slow storage", 5);
        } else {                                     /* > 7 min – force */
            kill_all();
            const char *seq[] = {
                "/system/shutdown/splash/stop-services",
                "/system/shutdown/splash/force-off3",
                "/system/shutdown/splash/force-off2",
                "/system/shutdown/splash/force-off1",
                "/system/shutdown/splash/force-off-final"
            };
            const char *msgs[] = {
                "stop services", "force off", "force off",
                "force off", "force off"
            };
            for (int i = 0; i < 5; ++i) {
                start_splash(seq[i], msgs[i], 6 + i);
                usleep(1000000);
                kill_splash();
            }
            /* last-ditch remount attempt */
            ro_ok = remount_ro();
            if (ro_ok < 0) {
                /* still failing – poweroff anyway */
                break;
            }
        }

        /* wait 10 s before next lap (unless we just succeeded) */
        if (ro_ok < 0) {
            long long slept = 0;
            while (slept < 10000) {
                usleep(100000);
                slept += 100;
                /* quick-check: did remount succeed in the meantime? */
                if (remount_ro() == 0) { ro_ok = 0; break; }
            }
        }
        kill_splash();
    }

    /* remount finally succeeded – clean splash and poweroff */
    kill_splash();
    sync();
    force_poweroff();
    return 0;
}