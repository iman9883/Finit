// fake-systemd.c
// its is a fake systemd implementation for FarazOS init (Finit)
// it provide minimal systemd features like dbus interface and journal socket
// its not a full systemd implementation , just a fake for compatibility purpose
// its is used by Finit to provide systemd compatibility for applications that expect systemd
// thats code only work on FarazOS
// its need a script for create runtime for each user
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <signal.h>
#include <pthread.h>
#include <dbus/dbus.h>
#include <sys/resource.h>
#include <sys/prctl.h>
#include <stdarg.h>
#include <time.h>

#define SYSTEMD_BUS_NAME "org.freedesktop.systemd1"
#define SYSTEMD_OBJECT_PATH "/org/freedesktop/systemd1"
#define RUNTIME_DIR_FMT "/run/user/%d"
#define JOURNAL_SOCKET_PATH "/run/systemd/journal/socket"
#define SYSTEMD_DIR "/run/systemd"
#define RUNTIME_DIR_BASE "/run/user"
#define FIX_RUNTIME_SCRIPT "/system/fix/runtime-dir" // runtime directory creator for each user

// ============================================================================
// DATA STRUCTURES
// ============================================================================

typedef struct {
    char *name;
    pid_t pid;
    char **env;
    int env_count;
    int *fds;
    int *fd_nums;
    int fd_count;
} Unit;

typedef struct {
    Unit **units;
    int count;
    int capacity;
    pthread_mutex_t lock;
} UnitManager;

static UnitManager manager = {0};

// ============================================================================
// LOGGING
// ============================================================================

static void log_info(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    fprintf(stderr, "[fake-systemd] INFO: ");
    vfprintf(stderr, fmt, args);
    fprintf(stderr, "\n");
    va_end(args);
}

static void log_error(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    fprintf(stderr, "[fake-systemd] ERROR: ");
    vfprintf(stderr, fmt, args);
    fprintf(stderr, "\n");
    va_end(args);
}

// ============================================================================
// RUNTIME DIRECTORY FIX
// ============================================================================

static void ensure_runtime_directory(void) {
    struct stat st;
    
    // Check if /run/user exists
    if (stat(RUNTIME_DIR_BASE, &st) == 0 && S_ISDIR(st.st_mode)) {
        log_info("Runtime directory %s exists", RUNTIME_DIR_BASE);
        return;
    }
    
    log_error("Runtime directory %s does not exist!", RUNTIME_DIR_BASE);
    log_info("Attempting to fix with script: %s", FIX_RUNTIME_SCRIPT);
    
    // Check if fix script exists and is executable
    if (access(FIX_RUNTIME_SCRIPT, X_OK) != 0) {
        log_error("Fix script %s not found or not executable", FIX_RUNTIME_SCRIPT);
        log_error("Please create the script or manually create %s", RUNTIME_DIR_BASE);
        log_error("Script should create /run/user and subdirectories for all users");
        exit(1);
    }
    
    // Execute the fix script
    log_info("Executing %s...", FIX_RUNTIME_SCRIPT);
    pid_t fix_pid = fork();
    
    if (fix_pid == -1) {
        log_error("Failed to fork for fix script: %s", strerror(errno));
        exit(1);
    }
    
    if (fix_pid == 0) {
        // Child: execute the fix script
        execl(FIX_RUNTIME_SCRIPT, FIX_RUNTIME_SCRIPT, NULL);
        log_error("Failed to execute fix script: %s", strerror(errno));
        _exit(1);
    }
    
    // Parent: wait for script to complete
    int status;
    if (waitpid(fix_pid, &status, 0) == -1) {
        log_error("Failed to wait for fix script: %s", strerror(errno));
        exit(1);
    }
    
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        log_info("Fix script completed successfully");
        
        // Verify the directory now exists
        if (stat(RUNTIME_DIR_BASE, &st) == 0 && S_ISDIR(st.st_mode)) {
            log_info("Verified %s now exists", RUNTIME_DIR_BASE);
        } else {
            log_error("Fix script completed but %s still missing", RUNTIME_DIR_BASE);
            exit(1);
        }
    } else {
        log_error("Fix script failed with status: %d", WEXITSTATUS(status));
        exit(1);
    }
}

// ============================================================================
// DIRECTORY CREATION
// ============================================================================

static void create_systemd_directories(void) {
    struct stat st;
    
    // Create /run/systemd (needed for journal socket)
    if (stat(SYSTEMD_DIR, &st) != 0) {
        if (mkdir(SYSTEMD_DIR, 0755) == -1 && errno != EEXIST) {
            log_error("Failed to create %s: %s", SYSTEMD_DIR, strerror(errno));
        } else {
            log_info("Created directory: %s", SYSTEMD_DIR);
        }
    } else {
        log_info("Directory exists: %s", SYSTEMD_DIR);
    }
    
    // Create /run/systemd/journal
    char journal_dir[256];
    snprintf(journal_dir, sizeof(journal_dir), "%s/journal", SYSTEMD_DIR);
    if (stat(journal_dir, &st) != 0) {
        if (mkdir(journal_dir, 0755) == -1 && errno != EEXIST) {
            log_error("Failed to create %s: %s", journal_dir, strerror(errno));
        } else {
            log_info("Created journal directory: %s", journal_dir);
        }
    } else {
        log_info("Journal directory exists: %s", journal_dir);
    }
}

// ============================================================================
// UNIT MANAGEMENT
// ============================================================================

static void init_unit_manager(void) {
    pthread_mutex_init(&manager.lock, NULL);
    manager.capacity = 32;
    manager.units = calloc(manager.capacity, sizeof(Unit *));
    if (!manager.units) {
        log_error("Failed to allocate unit manager");
        exit(1);
    }
}

static Unit *create_unit(const char *name) {
    Unit *unit = calloc(1, sizeof(Unit));
    if (!unit) {
        log_error("Failed to allocate unit");
        exit(1);
    }
    unit->name = strdup(name);
    unit->pid = -1;
    return unit;
}

static void add_unit(Unit *unit) {
    pthread_mutex_lock(&manager.lock);
    if (manager.count >= manager.capacity) {
        manager.capacity *= 2;
        Unit **new_units = realloc(manager.units, manager.capacity * sizeof(Unit *));
        if (!new_units) {
            log_error("Failed to realloc unit manager");
            exit(1);
        }
        manager.units = new_units;
    }
    manager.units[manager.count++] = unit;
    pthread_mutex_unlock(&manager.lock);
}

static Unit *find_unit(const char *name) {
    pthread_mutex_lock(&manager.lock);
    for (int i = 0; i < manager.count; i++) {
        if (strcmp(manager.units[i]->name, name) == 0) {
            pthread_mutex_unlock(&manager.lock);
            return manager.units[i];
        }
    }
    pthread_mutex_unlock(&manager.lock);
    return NULL;
}

// ============================================================================
// SOCKETPAIR CREATION
// ============================================================================

static int create_socketpair(int sv[2]) {
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == -1) {
        log_error("socketpair failed: %s", strerror(errno));
        return -1;
    }
    // Set close-on-exec on both FDs
    fcntl(sv[0], F_SETFD, FD_CLOEXEC);
    fcntl(sv[1], F_SETFD, FD_CLOEXEC);
    return 0;
}

// ============================================================================
// PROCESS SPAWNING
// ============================================================================

static pid_t spawn_process(const char *command, char **env, int env_count,
                          int *fds, int *fd_nums, int fd_count) {
    pid_t pid = fork();
    if (pid == -1) {
        log_error("fork failed: %s", strerror(errno));
        return -1;
    }

    if (pid == 0) {
        // Child process
        prctl(PR_SET_PDEATHSIG, SIGTERM); // Die if parent dies
        
        setsid();

        // Set environment variables
        for (int i = 0; i < env_count; i++) {
            putenv(strdup(env[i]));
        }

        // Set XDG environment
        char xdg_runtime[256];
        snprintf(xdg_runtime, sizeof(xdg_runtime), "XDG_RUNTIME_DIR=/run/user/%d", getuid());
        putenv(strdup(xdg_runtime));
        putenv("XDG_SESSION_TYPE=wayland");
        putenv("XDG_CURRENT_DESKTOP=COSMIC");

        // Duplicate FDs to specific numbers
        for (int i = 0; i < fd_count; i++) {
            if (fd_nums[i] >= 0 && fds[i] >= 0) {
                if (dup2(fds[i], fd_nums[i]) == -1) {
                    log_error("dup2(%d, %d) failed: %s", fds[i], fd_nums[i], strerror(errno));
                    _exit(1);
                }
                close(fds[i]);
            }
        }

        // Parse command
        char *cmd = strdup(command);
        int argc = 0;
        char *argv[128];
        char *token = strtok(cmd, " ");
        while (token && argc < 127) {
            argv[argc++] = token;
            token = strtok(NULL, " ");
        }
        argv[argc] = NULL;

        if (argc == 0) {
            log_error("Empty command");
            _exit(1);
        }

        execvp(argv[0], argv);
        log_error("execvp(%s) failed: %s", argv[0], strerror(errno));
        _exit(1);
    }

    // Parent process
    log_info("Spawned process '%s' with PID %d", command, pid);
    return pid;
}

// ============================================================================
// D-BUS METHOD HANDLERS
// ============================================================================

static dbus_bool_t handle_start_transient_unit(DBusConnection *conn, DBusMessage *msg) {
    DBusError error;
    dbus_error_init(&error);
    
    DBusMessageIter args, prop_iter;
    const char *unit_name = NULL;
    const char *mode = NULL;
    
    if (!dbus_message_iter_init(msg, &args)) {
        log_error("Failed to initialize message iterator");
        return FALSE;
    }
    
    dbus_message_iter_get_basic(&args, &unit_name);
    dbus_message_iter_next(&args);
    dbus_message_iter_get_basic(&args, &mode);
    dbus_message_iter_next(&args);
    dbus_message_iter_recurse(&args, &prop_iter);

    if (!unit_name) unit_name = "unknown.scope";

    log_info("StartTransientUnit called for: %s (mode: %s)", unit_name, mode ? mode : "replace");

    // Parse properties
    char command[4096] = {0};
    char **env_vars = calloc(256, sizeof(char *));
    if (!env_vars) {
        log_error("Failed to allocate env_vars");
        return FALSE;
    }
    int env_count = 0;
    int fds[32];
    int fd_nums[32];
    int fd_count = 0;

    while (dbus_message_iter_get_arg_type(&prop_iter) != DBUS_TYPE_INVALID) {
        DBusMessageIter entry_iter, var_iter;
        dbus_message_iter_recurse(&prop_iter, &entry_iter);
        
        const char *key = NULL;
        dbus_message_iter_get_basic(&entry_iter, &key);
        dbus_message_iter_next(&entry_iter);
        dbus_message_iter_recurse(&entry_iter, &var_iter);
        
        if (!key) continue;
        
        int arg_type = dbus_message_iter_get_arg_type(&var_iter);
        
        if (strcmp(key, "ExecStart") == 0 && arg_type == DBUS_TYPE_ARRAY) {
            DBusMessageIter arr_iter, struct_iter;
            dbus_message_iter_recurse(&var_iter, &arr_iter);
            
            if (dbus_message_iter_get_arg_type(&arr_iter) == DBUS_TYPE_STRUCT) {
                dbus_message_iter_recurse(&arr_iter, &struct_iter);
                
                // Skip path (first element)
                dbus_message_iter_next(&struct_iter);
                
                // Get argv array
                DBusMessageIter argv_iter;
                dbus_message_iter_recurse(&struct_iter, &argv_iter);
                
                // Build command from argv
                char cmd_part[1024];
                command[0] = '\0';
                
                while (dbus_message_iter_get_arg_type(&argv_iter) != DBUS_TYPE_INVALID) {
                    const char *arg;
                    dbus_message_iter_get_basic(&argv_iter, &arg);
                    
                    if (strchr(arg, ' ') != NULL) {
                        snprintf(cmd_part, sizeof(cmd_part), "\"%s\" ", arg);
                    } else {
                        snprintf(cmd_part, sizeof(cmd_part), "%s ", arg);
                    }
                    strncat(command, cmd_part, sizeof(command) - strlen(command) - 1);
                    
                    dbus_message_iter_next(&argv_iter);
                }
                
                // Remove trailing space
                size_t len = strlen(command);
                if (len > 0 && command[len - 1] == ' ') {
                    command[len - 1] = '\0';
                }
            }
        } else if (strcmp(key, "Environment") == 0 && arg_type == DBUS_TYPE_ARRAY) {
            DBusMessageIter arr_iter;
            dbus_message_iter_recurse(&var_iter, &arr_iter);
            
            while (dbus_message_iter_get_arg_type(&arr_iter) != DBUS_TYPE_INVALID) {
                const char *env;
                dbus_message_iter_get_basic(&arr_iter, &env);
                env_vars[env_count++] = strdup(env);
                dbus_message_iter_next(&arr_iter);
            }
        }
        
        dbus_message_iter_next(&prop_iter);
    }

    // Spawn the process (simplified - for real COSMIC, you'd need to handle FDs)
    pid_t pid = spawn_process(command, env_vars, env_count, fds, fd_nums, fd_count);
    
    // Create reply message
    DBusMessage *reply;
    if (pid > 0) {
        Unit *unit = create_unit(unit_name);
        unit->pid = pid;
        unit->env = env_vars;
        unit->env_count = env_count;
        add_unit(unit);
        
        reply = dbus_message_new_method_return(msg);
        const char *object_path = "/org/freedesktop/systemd1/unit/cosmic_1";
        dbus_message_append_args(reply, DBUS_TYPE_OBJECT_PATH, &object_path, DBUS_TYPE_INVALID);
    } else {
        reply = dbus_message_new_error(msg, "org.freedesktop.systemd1.Failed", "Failed to start unit");
    }
    
    dbus_connection_send(conn, reply, NULL);
    dbus_message_unref(reply);
    
    dbus_error_free(&error);
    return TRUE;
}

static dbus_bool_t handle_stop_unit(DBusConnection *conn, DBusMessage *msg) {
    const char *unit_name;
    dbus_message_get_args(msg, NULL, DBUS_TYPE_STRING, &unit_name, DBUS_TYPE_INVALID);
    
    log_info("StopUnit called for: %s", unit_name);
    
    Unit *unit = find_unit(unit_name);
    if (unit && unit->pid > 0) {
        kill(unit->pid, SIGTERM);
        log_info("Sent SIGTERM to PID %d", unit->pid);
    }
    
    DBusMessage *reply = dbus_message_new_method_return(msg);
    dbus_connection_send(conn, reply, NULL);
    dbus_message_unref(reply);
    return TRUE;
}

// ============================================================================
// D-BUS SERVER
// ============================================================================

static void *dbus_thread(void *arg) {
    DBusError err;
    DBusConnection *conn = NULL;
    DBusMessage *msg = NULL;

    dbus_error_init(&err);
    
    // Fix: Use system bus
    conn = dbus_bus_get(DBUS_BUS_SYSTEM, &err);
    
    if (dbus_error_is_set(&err)) {
        log_error("System bus connection failed: %s", err.message);
        dbus_error_free(&err);
        return NULL;
    }

    // Fix: Use session bus with flags
    int ret = dbus_bus_request_name(conn, SYSTEMD_BUS_NAME, 
                         DBUS_NAME_FLAG_ALLOW_REPLACEMENT | 
                         DBUS_NAME_FLAG_REPLACE_EXISTING,
                         &err);
    
    if (dbus_error_is_set(&err)) {
        log_error("Failed to acquire name: %s", err.message);
        log_error("You need to create a D-Bus policy file!");
        dbus_error_free(&err);
        return NULL;
    }
    
    if (ret != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER) {
        log_error("Name acquisition failed, return code: %d", ret);
        return NULL;
    }

    log_info("Successfully acquired D-Bus name: %s", SYSTEMD_BUS_NAME);

    // Main loop
    while (1) {
        dbus_connection_read_write(conn, 100);
        msg = dbus_connection_pop_message(conn);

        if (!msg) {
            usleep(50000);
            continue;
        }

        const char *member = dbus_message_get_member(msg);
        const char *interface = dbus_message_get_interface(msg);
        const char *object_path = dbus_message_get_path(msg);

        if (interface && object_path && 
            strcmp(interface, "org.freedesktop.systemd1.Manager") == 0 &&
            strcmp(object_path, SYSTEMD_OBJECT_PATH) == 0) {
            
            if (member && strcmp(member, "StartTransientUnit") == 0) {
                handle_start_transient_unit(conn, msg);
            } else if (member && strcmp(member, "StopUnit") == 0) {
                handle_stop_unit(conn, msg);
            } else if (member && strcmp(member, "GetUnit") == 0) {
                DBusMessage *reply = dbus_message_new_method_return(msg);
                const char *path = "/org/freedesktop/systemd1/unit/cosmic_1";
                dbus_message_append_args(reply, DBUS_TYPE_STRING, &path, DBUS_TYPE_INVALID);
                dbus_connection_send(conn, reply, NULL);
                dbus_message_unref(reply);
            }
        }
        
        dbus_message_unref(msg);
    }

    return NULL;
}

// ============================================================================
// JOURNALD SOCKET
// ============================================================================

static void *journal_thread(void *arg) {
    const char *runtime_dir = (const char *)arg;
    char sock_path[256];
    snprintf(sock_path, sizeof(sock_path), "%s/journal-log.sock", runtime_dir);
    
    // Remove old socket
    unlink(sock_path);
    
    int sock = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (sock == -1) {
        log_error("Failed to create journal socket: %s", strerror(errno));
        return NULL;
    }
    
    struct sockaddr_un addr = {0};
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, sock_path, sizeof(addr.sun_path) - 1);
    
    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) == -1) {
        log_error("Failed to bind journal socket: %s", strerror(errno));
        close(sock);
        return NULL;
    }
    
    chmod(sock_path, 0666);
    log_info("Journal socket created at %s", sock_path);
    
    // Create /run/systemd/journal/socket
    int systemd_sock = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (systemd_sock == -1) {
        log_error("Failed to create systemd journal socket: %s", strerror(errno));
        systemd_sock = -1;
    } else {
        struct sockaddr_un systemd_addr = {0};
        systemd_addr.sun_family = AF_UNIX;
        strncpy(systemd_addr.sun_path, JOURNAL_SOCKET_PATH, sizeof(systemd_addr.sun_path) - 1);
        
        if (bind(systemd_sock, (struct sockaddr *)&systemd_addr, sizeof(systemd_addr)) == -1) {
            log_error("Failed to bind systemd journal socket: %s", strerror(errno));
            close(systemd_sock);
            systemd_sock = -1;
        } else {
            chmod(JOURNAL_SOCKET_PATH, 0666);
            log_info("Systemd journal socket created at %s", JOURNAL_SOCKET_PATH);
        }
    }
    
    // Polling setup
    char buffer[8192];
    struct sockaddr_un client_addr;
    socklen_t client_len = sizeof(client_addr);
    
    fd_set readfds;
    int max_fd = sock;
    if (systemd_sock > max_fd) max_fd = systemd_sock;
    
    while (1) {
        FD_ZERO(&readfds);
        FD_SET(sock, &readfds);
        if (systemd_sock >= 0) FD_SET(systemd_sock, &readfds);
        
        struct timeval tv = {1, 0}; // 1 second timeout
        
        int ret = select(max_fd + 1, &readfds, NULL, NULL, &tv);
        if (ret < 0) {
            if (errno == EINTR) continue;
            log_error("select failed: %s", strerror(errno));
            break;
        }
        
        // Check both sockets (C-style iteration)
        int sockets[2] = {sock, systemd_sock};
        for (int i = 0; i < 2; i++) {
            int src_sock = sockets[i];
            if (src_sock < 0) continue;
            
            if (FD_ISSET(src_sock, &readfds)) {
                ssize_t n = recvfrom(src_sock, buffer, sizeof(buffer) - 1, 0,
                                    (struct sockaddr *)&client_addr, &client_len);
                if (n > 0) {
                    buffer[n] = '\0';
                    
                    // Parse journald format
                    char log_path[256];
                    snprintf(log_path, sizeof(log_path), "%s/cosmic-session.log", runtime_dir);
                    
                    FILE *log = fopen(log_path, "a");
                    if (log) {
                        time_t now = time(NULL);
                        char time_str[64];
                        strftime(time_str, sizeof(time_str), "%Y-%m-%dT%H:%M:%S",
                                localtime(&now));
                        
                        // Look for MESSAGE field
                        char *msg_start = strstr(buffer, "MESSAGE=");
                        if (msg_start) {
                            msg_start += 8;
                            char *msg_end = strchr(msg_start, '\n');
                            if (msg_end) *msg_end = '\0';
                            fprintf(log, "[%s] %s\n", time_str, msg_start);
                        } else {
                            fprintf(log, "[%s] %s\n", time_str, buffer);
                        }
                        
                        fflush(log);
                        fclose(log);
                    }
                }
            }
        }
    }
    
    return NULL;
}

// ============================================================================
// MAIN
// ============================================================================

int main(int argc, char *argv[]) {
    log_info("Fake systemd daemon starting...");
    
    // First: ensure runtime directory structure exists
    ensure_runtime_directory();
    
    // Create systemd directories
    create_systemd_directories();
    
    // Get runtime directory
    char runtime_dir[256];
    int uid = getuid();
    snprintf(runtime_dir, sizeof(runtime_dir), RUNTIME_DIR_FMT, uid);
    if (mkdir(runtime_dir, 0700) == -1 && errno != EEXIST) {
        log_error("Failed to create user runtime dir: %s", strerror(errno));
    }
    
    // Initialize unit manager
    init_unit_manager();
    
    // Signal handling
    signal(SIGCHLD, SIG_IGN);
    
    // Start journal thread
    pthread_t journal_tid;
    pthread_create(&journal_tid, NULL, journal_thread, (void *)runtime_dir);
    
    // Give journal time to start
    sleep(1);
    
    // Start D-Bus thread
    pthread_t dbus_tid;
    pthread_create(&dbus_tid, NULL, dbus_thread, NULL);
    
    log_info("Fake systemd daemon ready");
    log_info("Runtime dir: %s", runtime_dir);
    log_info("Systemd bus: %s", SYSTEMD_BUS_NAME);
    
    // Keep main thread alive
    pthread_join(dbus_tid, NULL);
    
    return 0;
}