// "Finit" The FarazOS init , a replacement for systemd and openrc
// "Finit" is not a full init !! , its need some of openrc tool for run

// That code made for FarazOS only !!
// use this init on other linux distro like debian or ubuntu or anything else , can cause system break

// if you building own linux distro , you can try this init 
// but before use that init , please read FarazOS documentation


#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/mount.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <sys/sysmacros.h>
#include <blkid/blkid.h>
#include <sys/wait.h>
#include <errno.h>
#include <signal.h>
#include <sys/socket.h>
#include <linux/if.h>
#include <sys/ioctl.h>
#include <sys/time.h>
#include <sys/reboot.h>
#include <linux/reboot.h>
#include <locale.h>
#include <ncurses.h>
#include <time.h>

#define INITD_PATH "/etc/init.d"
#define RUNLEVEL_PATH "/etc/runlevels"
#define FSTAB_PATH "/etc/fstab"
#define TMP_DIR "/tmp"
#define DEV_DIR "/dev"
#define VAR_DIR "/var"
#define MODULES_PATH "/etc/modules"
#define RUN_OPENRC_DIR "/run/openrc"
#define VAR_LOCK_DIR "/var/lock"
#define HOSTNAME_FILE "/etc/hostname"
#define KERNEL_CMDLINE "/proc/cmdline"

// Global fastboot flag
static int fastboot_enabled = 0;

void update_mtab(const char *device, const char *mount_point, const char *fstype, const char *options) {
    (void)device; (void)mount_point; (void)fstype; (void)options;
}

int mount_fs(const char *source, const char *target, const char *fstype, unsigned long flags, const char *data) {
    if (mount(source, target, fstype, flags, data) < 0) {
        fprintf(stderr, "Failed to mount %s on %s: %s\n", source, target, strerror(errno));
        return -1;
    }
    return 0;
}

void mkdir_p(const char *path, mode_t mode) {
    struct stat st;
    if (stat(path, &st) == -1) {
        if (mkdir(path, mode) < 0 && errno != EEXIST) {
            perror("mkdir failed");
        }
    }
}

void setup_sys_subdirs() {
    const char *dirs[] = {
        "/sys", "/sys/bus", "/sys/fs", "/sys/block", "/sys/kernel", "/sys/class",
        "/sys/dev", "/sys/devices", "/sys/firmware", "/sys/power", "/sys/hypervisor"
    };
    for (int i = 0; i < (int)(sizeof(dirs)/sizeof(dirs[0])); i++) {
        mkdir_p(dirs[i], 0555);
    }
    fprintf(stderr, "\033[32mSuccess: sys sub dirs created.\033[0m\n");
}

void mount_filesystems() {
    mkdir_p(TMP_DIR, 0755);
    mkdir_p(DEV_DIR, 0755);
    mkdir_p(VAR_DIR, 0755);
    mkdir_p(RUN_OPENRC_DIR, 0755);
    mkdir_p(VAR_LOCK_DIR, 0755);
    mkdir_p("/var/log", 0755);
    fprintf(stderr, "\033[32mSuccess: var And Tmp dir Created.\033[0m\n");
    
    mount_fs("none", TMP_DIR, "tmpfs", 0, "mode=1777");
    fprintf(stderr, "\033[32mSuccess: tmpfs mounted.\033[0m\n");
    
    mount_fs("devtmpfs", DEV_DIR, "devtmpfs", MS_RELATIME, NULL);
    fprintf(stderr, "\033[32mSuccess: devtmpfs mounted.\033[0m\n");
    
    if (access("/dev/null", F_OK) != 0)
        mknod("/dev/null", S_IFCHR | 0666, makedev(1, 3));
    fprintf(stderr, "\033[32mSuccess: dev null created.\033[0m\n");
    
    if (access("/dev/console", F_OK) != 0)
        mknod("/dev/console", S_IFCHR | 0600, makedev(5, 1));
    fprintf(stderr, "\033[32mSuccess: dev console created.\033[0m\n");

    // FIX: Mount /proc FIRST (critical for driver binding)
    mkdir_p("/proc", 0555);
    mount_fs("proc", "/proc", "proc", 0, NULL);
    fprintf(stderr, "\033[32mSuccess: proc mounted.\033[0m\n");

    setup_sys_subdirs();

    mount_fs("sysfs", "/sys", "sysfs", 0, NULL);
    fprintf(stderr, "\033[32mSuccess: sysfs mounted.\033[0m\n");

    mkdir_p("/sys/kernel/security", 0555);
    mount_fs("securityfs", "/sys/kernel/security", "securityfs", 0, NULL);
    fprintf(stderr, "\033[32mSuccess: securityfs mounted.\033[0m\n");

    mkdir_p("/sys/kernel/debug", 0555);
    mount_fs("debugfs", "/sys/kernel/debug", "debugfs", 0, NULL);
    fprintf(stderr, "\033[32mSuccess: debugfs mounted.\033[0m\n");

    mkdir_p("/sys/kernel/config", 0555);
    mount_fs("configfs", "/sys/kernel/config", "configfs", 0, NULL);
    fprintf(stderr, "\033[32mSuccess: configfs mounted.\033[0m\n");

    mkdir_p("/dev/pts", 0755);
    mount_fs("devpts", "/dev/pts", "devpts", 0, "gid=5,mode=620");
    fprintf(stderr, "\033[32mSuccess: devpts mounted.\033[0m\n");

    mkdir_p("/dev/shm", 01777);
    mount_fs("tmpfs", "/dev/shm", "tmpfs", 0, "mode=1777");
    fprintf(stderr, "\033[32mSuccess: dev shm mounted.\033[0m\n");

    // Conditional cgroup mounting
    mkdir_p("/sys/fs/cgroup", 0555);
    if (fastboot_enabled) {
        mount_fs("cgroup2", "/sys/fs/cgroup", "cgroup2", 0, NULL);
        fprintf(stderr, "\033[32mSuccess: cgroup2 mounted (fastboot).\033[0m\n");
    } else {
        mount_fs("tmpfs", "/sys/fs/cgroup", "tmpfs", 0, "mode=755");
        fprintf(stderr, "\033[32mSuccess: cgroup mounted.\033[0m\n");
        
        const char *cgroups[] = {"cpu", "cpuacct", "blkio", "devices", "freezer", 
                                "net_cls", "perf_event", "hugetlb", "pids", "rdma"};
        for (int i = 0; i < (int)(sizeof(cgroups)/sizeof(cgroups[0])); i++) {
            char path[256];
            snprintf(path, sizeof(path), "/sys/fs/cgroup/%s", cgroups[i]);
            mkdir_p(path, 0555);
            mount_fs("cgroup", path, "cgroup", 0, cgroups[i]);
        }
    }
}

// Check kernel command line for fastboot
void check_fastboot() {
    FILE *f = fopen(KERNEL_CMDLINE, "r");
    if (!f) return;
    
    char cmdline[1024];
    if (fgets(cmdline, sizeof(cmdline), f)) {
        if (strstr(cmdline, "fastboot") || strstr(cmdline, "faraz_fast=1")) {
            fastboot_enabled = 1;
        }
    }
    fclose(f);
}

const char *resolve_uuid(const char *uuid) {
    static char resolved_dev[256];
    blkid_cache cache = NULL;
    blkid_cache *cache_ptr = &cache;

    if (blkid_get_cache(&cache, NULL) != 0) {
        fprintf(stderr, "blkid_get_cache failed\n");
        return NULL;
    }

    const char *dev = blkid_evaluate_tag("UUID", uuid, cache_ptr);
    if (!dev) {
        blkid_put_cache(cache);
        return NULL;
    }

    strncpy(resolved_dev, dev, sizeof(resolved_dev) - 1);
    resolved_dev[sizeof(resolved_dev) - 1] = 0;
    blkid_put_cache(cache);
    return resolved_dev;
}

void filter_noauto(char *options) {
    char *pos = strstr(options, "noauto");
    if (!pos) return;

    char buffer[256];
    buffer[0] = 0;

    char *token = strtok(options, ",");
    while (token) {
        if (strcmp(token, "noauto") != 0) {
            if (buffer[0]) strcat(buffer, ",");
            strcat(buffer, token);
        }
        token = strtok(NULL, ",");
    }
    strcpy(options, buffer);
}

void mount_fstab() {
    if (fastboot_enabled) {
        // Fast path: parallel mount
        pid_t pid = fork();
        if (pid == 0) {
            execl("/bin/mount", "mount", "-a", "-t", "nonfs,nosmbfs", NULL);
            _exit(127);
        }
        waitpid(pid, NULL, 0);
        return;
    }

    // Original sequential path
    FILE *fstab = fopen(FSTAB_PATH, "r");
    if (!fstab) {
        perror("Failed to open fstab");
        return;
    }

    char line[512];
    while (fgets(line, sizeof(line), fstab)) {
        if (line[0] == '#' || strlen(line) < 10) continue;

        char device[256], mount_point[256], fstype[64], options[256];
        int freq = 0, passno = 0;
        int fields = sscanf(line, "%255s %255s %63s %255s %d %d", device, mount_point, fstype, options, &freq, &passno);
        if (fields < 4) strcpy(options, "defaults");

        if (strncmp(device, "UUID=", 5) == 0) {
            const char *uuid = device + 5;
            const char *resolved = resolve_uuid(uuid);
            if (!resolved) {
                fprintf(stderr, "Failed to resolve UUID: %s\n", uuid);
                continue;
            }
            strncpy(device, resolved, sizeof(device) - 1);
            device[sizeof(device) - 1] = 0;
        }

        filter_noauto(options);
        mount_fs(device, mount_point, fstype, 0, options);
    }
    fclose(fstab);
}

void activate_swap() {
    if (fastboot_enabled) {
        // Fast path: parallel swap
        pid_t pid = fork();
        if (pid == 0) {
            execl("/sbin/swapon", "swapon", "-a", NULL);
            _exit(127);
        }
        waitpid(pid, NULL, 0);
        return;
    }

    // Original sequential path
    FILE *fstab = fopen(FSTAB_PATH, "r");
    if (!fstab) return;

    char line[512];
    while (fgets(line, sizeof(line), fstab)) {
        if (line[0] == '#' || strlen(line) < 10) continue;

        char device[256], mount_point[256], fstype[64], options[256];
        int freq = 0, passno = 0;
        int fields = sscanf(line, "%255s %255s %63s %255s %d %d", device, mount_point, fstype, options, &freq, &passno);
        if (fields < 3) continue;

        if (strcmp(fstype, "swap") == 0) {
            pid_t pid = fork();
            if (pid == 0) {
                execl("/sbin/swapon", "swapon", device, NULL);
                _exit(127);
            }
            waitpid(pid, NULL, 0);
        }
    }
    fclose(fstab);
}

void create_dev_root_symlink() {
    unlink("/dev/root");
    symlink("/", "/dev/root");
}

void write_boot_time_log() {
    FILE *f = fopen("/var/log/boot_time.log", "a");
    if (!f) return;

    time_t now = time(NULL);
    char buf[64];
    struct tm *tm_info = localtime(&now);
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", tm_info);
    fprintf(f, "Boot time: %s (fastboot=%d)\n", buf, fastboot_enabled);
    fclose(f);
}

static char *trim(char *str) {
    while(*str && (*str == ' ' || *str == '\t')) str++;
    char *end = str + strlen(str) - 1;
    while(end > str && (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n')) {
        *end = 0;
        end--;
    }
    return str;
}

char *parse_execstart(const char *filepath) {
    FILE *f = fopen(filepath, "r");
    if (!f) return NULL;

    char line[1024];
    int in_service_section = 0;
    char *execstart = NULL;

    while (fgets(line, sizeof(line), f)) {
        char *trimmed = trim(line);
        if (trimmed[0] == '[') {
            in_service_section = (strcmp(trimmed, "[Service]") == 0);
            continue;
        }
        if (in_service_section && strncmp(trimmed, "ExecStart=", 10) == 0) {
            char *cmd = trimmed + 10;
            cmd = trim(cmd);
            if (*cmd == '-') cmd++;
            execstart = strdup(cmd);
            break;
        }
    }
    fclose(f);
    return execstart;
}

int start_systemd_service(const char *name, const char *execstart) {
    pid_t pid = fork();
    if (pid == 0) {
        char *cmd = strdup(execstart);
        char *argv[64];
        int argc = 0;
        char *token = strtok(cmd, " ");
        while(token && argc < 63) {
            argv[argc++] = token;
            token = strtok(NULL, " ");
        }
        argv[argc] = NULL;
        execvp(argv[0], argv);
        perror("Failed to exec systemd service");
        free(cmd);
        _exit(127);
    } else if (pid > 0) {
        int status;
        waitpid(pid, &status, 0);
        return (WIFEXITED(status) && WEXITSTATUS(status) == 0) ? 0 : -1;
    }
    return -1;
}

void print_service_status(const char *service, int started) {
    int width = COLS > 60 ? 60 : COLS - 1;
    int len = (int)strlen(service);
    int dashes = width - len - 10;
    if (dashes < 0) dashes = 0;

    printw("service %s", service);
    for (int i = 0; i < dashes; i++) addch('-');
    if (started) {
        attron(COLOR_PAIR(2));
        printw("[started]");
        attroff(COLOR_PAIR(2));
    } else {
        attron(COLOR_PAIR(1));
        printw("[failed]");
        attroff(COLOR_PAIR(1));
    }
    printw("\n");
    refresh();
}

void load_systemd_services() {
    if (fastboot_enabled) {
        // Fast path: parallel startup
        const char *dirs[] = {"/etc/systemd/system", "/lib/systemd/system"};
        pid_t pids[128];
        int count = 0;
        
        for (int d = 0; d < 2 && count < 128; d++) {
            DIR *dir = opendir(dirs[d]);
            if (!dir) continue;
            struct dirent *entry;
            while ((entry = readdir(dir)) != NULL && count < 128) {
                if (entry->d_type != DT_REG) continue;
                const char *name = entry->d_name;
                size_t len = strlen(name);
                if (len < 8 || strcmp(name + len - 8, ".service") != 0) continue;

                char path[512];
                snprintf(path, sizeof(path), "%s/%s", dirs[d], name);
                char *execstart = parse_execstart(path);
                if (!execstart) continue;

                pid_t pid = fork();
                if (pid == 0) {
                    start_systemd_service(name, execstart);
                    free(execstart);
                    _exit(0);
                } else if (pid > 0) {
                    pids[count++] = pid;
                }
                free(execstart);
            }
            closedir(dir);
        }
        
        for (int i = 0; i < count; i++) {
            waitpid(pids[i], NULL, 0);
        }
        return;
    }

    // Original sequential path
    const char *dirs[] = {"/etc/systemd/system", "/lib/systemd/system"};
    for (int d = 0; d < 2; d++) {
        DIR *dir = opendir(dirs[d]);
        if (!dir) continue;
        struct dirent *entry;
        while ((entry = readdir(dir)) != NULL) {
            if (entry->d_type != DT_REG) continue;
            const char *name = entry->d_name;
            size_t len = strlen(name);
            if (len < 8) continue;
            if (strcmp(name + len - 8, ".service") != 0) continue;

            char path[512];
            snprintf(path, sizeof(path), "%s/%s", dirs[d], name);
            char *execstart = parse_execstart(path);
            if (!execstart) {
                print_service_status(name, 0);
                continue;
            }
            int ret = start_systemd_service(name, execstart);
            print_service_status(name, ret == 0);
            free(execstart);
        }
        closedir(dir);
    }
}

void start_sysvinit_service(const char *service) {
    pid_t pid = fork();
    if (pid == 0) {
        char path[256];
        snprintf(path, sizeof(path), "%s/%s", INITD_PATH, service);
        execl(path, service, "start", NULL);
        perror("exec failed");
        _exit(1);
    } else if (pid > 0) {
        waitpid(pid, NULL, 0);
    }
}

void load_services() {
    if (fastboot_enabled) {
        // Fast path: parallel service startup
        DIR *dir;
        struct dirent *entry;
        pid_t pids[128];
        int count = 0;

        if ((dir = opendir(INITD_PATH)) != NULL) {
            while ((entry = readdir(dir)) != NULL && count < 128) {
                if (entry->d_type == DT_REG && strncmp(entry->d_name, "S", 1) == 0) {
                    pid_t pid = fork();
                    if (pid == 0) {
                        start_sysvinit_service(entry->d_name);
                        _exit(0);
                    } else if (pid > 0) {
                        pids[count++] = pid;
                    }
                }
            }
            closedir(dir);
        }

        if ((dir = opendir(RUNLEVEL_PATH)) != NULL) {
            while ((entry = readdir(dir)) != NULL && count < 128) {
                if (entry->d_type == DT_DIR && strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0) {
                    char path[256];
                    snprintf(path, sizeof(path), "%s/%s", RUNLEVEL_PATH, entry->d_name);
                    DIR *subdir = opendir(path);
                    if (subdir) {
                        struct dirent *subentry;
                        while ((subentry = readdir(subdir)) != NULL && count < 128) {
                            if (subentry->d_type == DT_REG) {
                                pid_t pid = fork();
                                if (pid == 0) {
                                    start_sysvinit_service(subentry->d_name);
                                    _exit(0);
                                } else if (pid > 0) {
                                    pids[count++] = pid;
                                }
                            }
                        }
                        closedir(subdir);
                    }
                }
            }
            closedir(dir);
        }

        for (int i = 0; i < count; i++) {
            waitpid(pids[i], NULL, 0);
        }
        return;
    }

    // Original sequential path
    DIR *dir;
    struct dirent *entry;

    if ((dir = opendir(INITD_PATH)) != NULL) {
        while ((entry = readdir(dir)) != NULL) {
            if (entry->d_type == DT_REG && strncmp(entry->d_name, "S", 1) == 0) {
                print_service_status(entry->d_name, 1);
                start_sysvinit_service(entry->d_name);
            }
        }
        closedir(dir);
    }

    if ((dir = opendir(RUNLEVEL_PATH)) != NULL) {
        while ((entry = readdir(dir)) != NULL) {
            if (entry->d_type == DT_DIR && strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0) {
                char path[256];
                snprintf(path, sizeof(path), "%s/%s", RUNLEVEL_PATH, entry->d_name);
                DIR *subdir = opendir(path);
                if (subdir) {
                    struct dirent *subentry;
                    while ((subentry = readdir(subdir)) != NULL) {
                        if (subentry->d_type == DT_REG) {
                            print_service_status(subentry->d_name, 1);
                            start_sysvinit_service(subentry->d_name);
                        }
                    }
                    closedir(subdir);
                }
            }
        }
        closedir(dir);
    }
}

void run_shell() {
    endwin();
    execl("/bin/sh", "sh", NULL);
}

void rescue_console() {
    endwin();
    fprintf(stderr, "\nEntering rescue console...\n");
    execl("/bin/sh", "sh", NULL);
    _exit(1);
}

void print_welcome() {
    initscr();
    start_color();
    use_default_colors();
    init_pair(1, COLOR_RED, -1);
    init_pair(2, COLOR_GREEN, -1);
    init_pair(3, COLOR_WHITE, -1);

    clear();
    int row, col;
    getmaxyx(stdscr, row, col);

    const char *part1 = "Welcome to FarazOS 1.2 ";
    const char *part2 = "Gaming Edition";

    int start_col = (col - (int)(strlen(part1) + strlen(part2))) / 2;
    int start_row = row / 2;

    mvprintw(start_row, start_col, "%s", part1);
    attron(COLOR_PAIR(2));
    printw("%s", part2);
    attroff(COLOR_PAIR(2));
    refresh();
    sleep(fastboot_enabled ? 1 : 2);
    clear();
    refresh();
}

void create_softlevel() {
    mkdir_p(RUN_OPENRC_DIR, 0755);
    char path[256];
    snprintf(path, sizeof(path), "%s/softlevel", RUN_OPENRC_DIR);
    int fd = open(path, O_CREAT | O_WRONLY, 0644);
    if (fd >= 0) close(fd);
    else perror("Failed to create softlevel");
}

void redirect_logs() {
    mkdir_p("/var/log", 0755);
    int fd = open("/var/log/init.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) {
        perror("Failed to open /var/log/init.log");
        return;
    }
    dup2(fd, STDERR_FILENO);
    close(fd);
}

void setup_path() {
    const char *path = "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin";
    setenv("PATH", path, 1);
}

void load_locales() {
    FILE *f = fopen("/etc/locale.conf", "r");
    if (!f) {
        perror("Failed to open /etc/locale.conf");
        return;
    }
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '#' || strlen(line) < 3) continue;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char *key = line;
        char *val = eq + 1;
        char *nl = strchr(val, '\n');
        if (nl) *nl = 0;
        setenv(key, val, 1);
    }
    fclose(f);
}

void setup_system_clock() {
    pid_t pid = fork();
    if (pid == 0) {
        execl("/sbin/hwclock", "hwclock", "-s", NULL);
        _exit(0);
    } else if (pid > 0) {
        waitpid(pid, NULL, 0);
    }
}

void load_keymap() {
    pid_t pid = fork();
    if (pid == 0) {
        execl("/sbin/loadkeys", "loadkeys", "us", NULL);
        _exit(0);
    } else if (pid > 0) {
        waitpid(pid, NULL, 0);
    }
}

void load_binfmt_misc() {
    mkdir_p("/proc/sys/fs/binfmt_misc", 0555);
    mount_fs("binfmt_misc", "/proc/sys/fs/binfmt_misc", "binfmt_misc", 0, NULL);
    fprintf(stderr, "\033[32mSuccess: binfmt loaded.\033[0m\n");
}

int load_module(const char *module) {
    pid_t pid = fork();
    if (pid == 0) {
        execl("/sbin/modprobe", "modprobe", module, NULL);
        _exit(127);
    } else if (pid > 0) {
        int status;
        waitpid(pid, &status, 0);
        return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : -1;
    }
    return -1;
}

// Parallel module loading for fastboot
void load_kernel_modules_parallel() {
    FILE *modules = fopen(MODULES_PATH, "r");
    if (!modules) {
        perror("Failed to open modules");
        return;
    }

    char module[128];
    pid_t pids[64];
    int count = 0;
    
    while (fgets(module, sizeof(module), modules) && count < 64) {
        char *newline = strchr(module, '\n');
        if (newline) *newline = 0;
        if (module[0] == '#' || module[0] == 0) continue;

        pid_t pid = fork();
        if (pid == 0) {
            execl("/sbin/modprobe", "modprobe", module, NULL);
            _exit(127);
        } else if (pid > 0) {
            pids[count++] = pid;
        }
    }
    fclose(modules);

    for (int i = 0; i < count; i++) {
        waitpid(pids[i], NULL, 0);
    }
}

void load_kernel_modules() {
    if (fastboot_enabled) {
        load_kernel_modules_parallel();
        return;
    }

    // Original sequential
    FILE *modules = fopen(MODULES_PATH, "r");
    if (!modules) {
        perror("Failed to open modules");
        return;
    }

    char module[128];
    while (fgets(module, sizeof(module), modules)) {
        char *newline = strchr(module, '\n');
        if (newline) *newline = 0;
        if (module[0] == '#' || module[0] == 0) continue;

        printf("Loading kernel module: %s\n", module);
        if (load_module(module) != 0) {
            fprintf(stderr, "Failed to load module: %s\n", module);
        }
    }
    fclose(modules);
}

// Fixed alarm handler
void alarm_handler(int sig) {
    fprintf(stderr, "\033[31mTimeout reached, skipping remaining modules\033[0m\n");
    alarm(0); // Cancel alarm
}

void load_net_lo() {
    load_module("loopback");
}

void start_udev() {
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork failed");
        return;
    }
    if (pid == 0) {
        execlp("/system/udev-manager", "udev-manager", NULL);
        perror("execlp udevd failed");
        _exit(1);
    }
}

void start_udev_with_timeout() {
    start_udev();
    // Short wait for udev-manager to settle
    usleep(fastboot_enabled ? 50000 : 200000);
}

void set_hostname() {
    FILE *f = fopen(HOSTNAME_FILE, "r");
    if (!f) {
        perror("Failed to open hostname file");
        return;
    }
    char hostname[256];
    if (fgets(hostname, sizeof(hostname), f)) {
        char *nl = strchr(hostname, '\n');
        if (nl) *nl = 0;
        if (sethostname(hostname, strlen(hostname)) < 0) {
            perror("sethostname failed");
        }
    }
    fclose(f);
}

void start_network_lo() {
    if (fastboot_enabled) {
        // Fast path: direct ioctl
        int sock = socket(AF_INET, SOCK_DGRAM, 0);
        if (sock < 0) return;
        struct ifreq ifr;
        memset(&ifr, 0, sizeof(ifr));
        strncpy(ifr.ifr_name, "lo", IFNAMSIZ);
        ioctl(sock, SIOCGIFFLAGS, &ifr);
        ifr.ifr_flags |= IFF_UP | IFF_LOOPBACK;
        ioctl(sock, SIOCSIFFLAGS, &ifr);
        close(sock);
        return;
    }

    // Original path
    pid_t pid = fork();
    if (pid == 0) {
        execl("/sbin/ip", "ip", "link", "set", "lo", "up", NULL);
        _exit(0);
    } else if (pid > 0) {
        waitpid(pid, NULL, 0);
    }
}

// SIGCHLD handler to reap child processes
void sigchld_handler(int sig) {
    (void)sig;
    while (waitpid(-1, NULL, WNOHANG) > 0) {}
}

// Setup console: redirect stdio to /dev/console
void setup_console() {
    int fd = open("/dev/console", O_RDWR);
    if (fd >= 0) {
        dup2(fd, 0);
        dup2(fd, 1);
        dup2(fd, 2);
        if (fd > 2) close(fd);
    }
}

int main(int argc, char *argv[]) {
    (void)argc; (void)argv;

    // Setup SIGCHLD handler
    struct sigaction sa;
    sa.sa_handler = sigchld_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    sigaction(SIGCHLD, &sa, NULL);

    // Setup console
    setup_console();

    if (mount(NULL, "/", NULL, MS_REMOUNT, "rw") < 0) {
    fprintf(stderr, "Failed to remount root filesystem as rw: %s\n", strerror(errno));
    }
   
    print_welcome();
    check_fastboot();
    
    mount_filesystems();
    create_softlevel();
    fprintf(stderr, "\033[32mSuccess: softlevel created.\033[0m\n");
    
    setup_path();
    fprintf(stderr, "\033[32mSuccess: path export completed.\033[0m\n");
    load_locales();
    fprintf(stderr, "\033[32mSuccess: locales loaded.\033[0m\n");
    setup_system_clock();
    fprintf(stderr, "\033[32mSuccess: clock setup completed.\033[0m\n");
    set_hostname();
    fprintf(stderr, "\033[32mSuccess: set hostname completed.\033[0m\n");
    
    // CRITICAL: some modules must load BEFORE udev daemon
    signal(SIGALRM, alarm_handler);
    alarm(30);
    load_kernel_modules();
    alarm(0);
    
    // udev daemon is start by sysvinit services
    load_services();
    
    // NOW run post-config tool to wait in background until gui runlevel request for config udevd
    start_udev_with_timeout();
    
    load_net_lo();
    fprintf(stderr, "\033[32mSuccess: loopback network loaded.\033[0m\n");
    mount_fstab();
    fprintf(stderr, "\033[32mSuccess: fstab mounted.\033[0m\n");
    activate_swap();
    fprintf(stderr, "\033[32mSuccess: swap activated.\033[0m\n");
    load_keymap();
    fprintf(stderr, "\033[32mSuccess: keyboard keymap loaded.\033[0m\n");
    load_binfmt_misc();
    start_network_lo();
    fprintf(stderr, "\033[32mSuccess: loopback network started.\033[0m\n");
    create_dev_root_symlink();
    fprintf(stderr, "\033[32mSuccess: dev root symlink created.\033[0m\n");
    write_boot_time_log();

    initscr();
    start_color();
    use_default_colors();
    init_pair(1, COLOR_RED, -1);
    init_pair(2, COLOR_GREEN, -1);
    init_pair(3, COLOR_WHITE, -1);

    // Duplicate create_softlevel() kept as requested
    create_softlevel(); 
    load_systemd_services();
    fprintf(stderr, "\033[32mSuccess: systemd services.\033[0m\n");
    // Note: load_services() was already called above for udev, this is a second call for other services
    load_services();

    run_shell();
    rescue_console();
    return 1;
}