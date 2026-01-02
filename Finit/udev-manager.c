#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <sys/mount.h>
#include <string.h>
#include <errno.h>
#include <stdbool.h>
#include <time.h>
#include <stdarg.h>


// eudev have some problem for creating device node after loading drivers 
// so finit run that code 
// its listen in background until get a signal to trigger all device node 

// Configuration
#define UDEV_QUEUE_DIR      "/run/udev/queue"
#define UDEV_CONTROL_SOCK   "/run/udev/control"
#define UDEV_MANAGER_FILE   "/run/udev-manager"
#define MOUNT_POINT         "/"
#define LOG_FILE            "/var/log/FarazOS-udev-manager.log"
#define LOG_DIR             "/var/log"

// Ensure log directory exists
static int ensure_log_directory(void) {
    struct stat st;
    if (stat(LOG_DIR, &st) != 0) {
        if (mkdir(LOG_DIR, 0755) != 0) {
            fprintf(stderr, "Failed to create %s: %s\n", LOG_DIR, strerror(errno));
            return -1;
        }
    }
    return 0;
}

// Logging function
static void log_message(const char *level, const char *fmt, ...) {
    FILE *fp = fopen(LOG_FILE, "a");
    if (!fp) {
        fprintf(stderr, "Failed to open log file %s: %s\n", LOG_FILE, strerror(errno));
        return;
    }

    // Get current timestamp
    time_t now = time(NULL);
    struct tm *tm_info = localtime(&now);
    char timestamp[32];
    strftime(timestamp, sizeof(timestamp), "%Y-%m-%d %H:%M:%S", tm_info);

    // Get PID
    pid_t pid = getpid();

    // Print timestamp, PID, and level
    fprintf(fp, "[%s] [%d] %s: ", timestamp, (int)pid, level);

    // Print the actual message
    va_list args;
    va_start(args, fmt);
    vfprintf(fp, fmt, args);
    va_end(args);

    fprintf(fp, "\n");
    fclose(fp);
}

// Helper macros
#define LOG_INFO(...)   log_message("INFO", __VA_ARGS__)
#define LOG_WARNING(...) log_message("WARNING", __VA_ARGS__)
#define LOG_ERROR(...)  log_message("ERROR", __VA_ARGS__)
#define LOG_DEBUG(...)  log_message("DEBUG", __VA_ARGS__)

// Check if filesystem is read-only
static bool is_filesystem_readonly(const char *path) {
    struct statfs fs_stat;
    if (statfs(path, &fs_stat) != 0) {
        LOG_ERROR("statfs(%s) failed: %s", path, strerror(errno));
        return false; // Assume writable on error to avoid remount attempts
    }
    return (fs_stat.f_flags & MS_RDONLY);
}

// Remount filesystem as read-write
static int remount_readwrite(const char *path) {
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "mount -o remount,rw %s 2>/dev/null", path);
    
    int ret = system(cmd);
    if (ret != 0) {
        LOG_ERROR("Failed to remount %s as read-write (exit code: %d)", path, ret);
        return -1;
    }
    
    // Verify
    if (is_filesystem_readonly(path)) {
        LOG_ERROR("Filesystem %s is still read-only after remount", path);
        return -1;
    }
    
    LOG_INFO("Successfully remounted %s as read-write", path);
    return 0;
}

// Create directory
static int create_directory(const char *path, mode_t mode) {
    if (mkdir(path, mode) == -1 && errno != EEXIST) {
        LOG_ERROR("Failed to create %s: %s", path, strerror(errno));
        return -1;
    }
    return 0;
}

// Wait for file to appear
static void wait_for_file(const char *filepath) {
    struct stat st;
    int attempts = 0;
    
    while (stat(filepath, &st) != 0) {
        sleep(1);
        attempts++;
        if (attempts % 30 == 0) {
            LOG_INFO("Still waiting for %s... (%d seconds)", filepath, attempts);
        }
    }
    
    LOG_INFO("File appeared: %s", filepath);
}

// Execute udevadm commands
static void execute_udev_commands(void) {
    const char *commands[] = {
        "udevadm control --reload-rules",
        "udevadm trigger --attr-match=dev --action=add",
        "udevadm trigger --subsystem-match=net --action=add",
        "udevadm trigger --type=subsystems --action=add",
        "udevadm trigger --subsystem-match=i2c --subsystem-match=input",
        "udevadm trigger --subsystem-match=input",
        "udevadm trigger --type=devices --action=add",
        "udevadm settle",
        NULL
    };
    
    for (int i = 0; commands[i] != NULL; i++) {
        LOG_INFO("Executing: %s", commands[i]);
        int ret = system(commands[i]);
        if (ret != 0) {
            LOG_WARNING("Command failed with code %d: %s", ret, commands[i]);
        } else {
            LOG_DEBUG("Command succeeded: %s", commands[i]);
        }
    }
}

// Daemonize process
static void daemonize(void) {
    pid_t pid = fork();
    if (pid < 0) {
        LOG_ERROR("fork() failed: %s", strerror(errno));
        exit(EXIT_FAILURE);
    }
    
    if (pid > 0) {
        exit(EXIT_SUCCESS); // Parent exits
    }
    
    if (setsid() < 0) {
        LOG_ERROR("setsid() failed: %s", strerror(errno));
        exit(EXIT_FAILURE);
    }
    
    if (chdir("/") < 0) {
        LOG_ERROR("chdir() failed: %s", strerror(errno));
        exit(EXIT_FAILURE);
    }
    
    close(STDIN_FILENO);
    close(STDOUT_FILENO);
    close(STDERR_FILENO);
}

int main(void) {
    // Check root
    if (geteuid() != 0) {
        fprintf(stderr, "This program must be run as root\n");
        exit(EXIT_FAILURE);
    }
    
    // Step 1: Check and remount filesystem
    if (is_filesystem_readonly(MOUNT_POINT)) {
        fprintf(stderr, "Detected read-only filesystem, remounting...\n");
        if (remount_readwrite(MOUNT_POINT) != 0) {
            fprintf(stderr, "Critical: Cannot remount filesystem, exiting\n");
            exit(EXIT_FAILURE);
        }
    }
    
    // Ensure log directory exists (after remount)
    if (ensure_log_directory() != 0) {
        fprintf(stderr, "Warning: Could not ensure log directory exists\n");
    }
    
    LOG_INFO("Starting udev boot setup");
    
    // Step 2: Create /run/udev/queue directory
    if (create_directory("/run/udev", 0755) == 0) {
        create_directory(UDEV_QUEUE_DIR, 0755);
    }
    
    // Step 3: Daemonize
    daemonize();
    LOG_INFO("Daemonized, waiting for udev...");
    
    // Step 4: Wait for udev control socket
    wait_for_file(UDEV_CONTROL_SOCK);
    
    // Step 5: Wait for udev-manager file
    wait_for_file(UDEV_MANAGER_FILE);
    
    // Step 6: Execute udevadm commands
    LOG_INFO("All prerequisites met, executing udevadm commands");
    execute_udev_commands();
    
    LOG_INFO("udev boot setup completed successfully");
    return 0;
}