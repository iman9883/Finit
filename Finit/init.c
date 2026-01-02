/*
 * finit - A minimal system for handle things like dietsplash, its written for FarazOS
 * Reads services from /etc/init.d/services.json and then hands over control to Finit.
 *
 * Usage:
 *   ./sbin/init
 *
 * The JSON file format at /etc/init.d/services.json:
 * {
 *   "services": [
 *     {
 *       "name": "service1",
 *       "command": "/bin/sh /path/to/service1.sh"
 *     },
 *     {
 *       "name": "service2",
 *       "command": "/bin/bash /path/to/service2.sh"
 *     }
 *   ]
 * }
 *
 * This simple init spawns all services listed without dependencies.
 * After starting these services, it executes the OpenRC init script.
 *
 * Note:
 * - This program is a only designed for FarazOS and not work on other Linux distributions.
 * - Run with appropriate privileges.
 * - OpenRC must be installed separately. because Finit need some of openrc tools
 * 
 * Thanks for Reading notes
 */

#define _POSIX_C_SOURCE 200809L 

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <signal.h>
#include <errno.h>

#define MAX_SERVICES 64
#define MAX_CMD_LEN 1024
#define MAX_NAME_LEN 256

typedef struct {
    char name[MAX_NAME_LEN];
    char command[MAX_CMD_LEN];
    pid_t pid;
} Service;

static Service services[MAX_SERVICES];
static int service_count = 0;

// Simple JSON parsing: We look for "services":[ ... ] array and parse name and command strings
// It assumes the JSON is well-formed and simple (no nested objects inside service objects except name and command strings)

static char *read_file(const char *filename) {
    FILE *f = fopen(filename, "r");
    if (!f) {
        perror("fopen");
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        perror("fseek");
        fclose(f);
        return NULL;
    }
    long size = ftell(f);
    if (size < 0) {
        perror("ftell");
        fclose(f);
        return NULL;
    }
    rewind(f);
    char *buf = malloc(size + 1);
    if (!buf) {
        fprintf(stderr, "Out of memory\n");
        fclose(f);
        return NULL;
    }
    if (fread(buf, 1, size, f) != (size_t)size) {
        perror("fread");
        free(buf);
        fclose(f);
        return NULL;
    }
    buf[size] = '\0';
    fclose(f);
    return buf;
}

// Skip whitespace
static const char* skip_whitespace(const char *p) {
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++;
    return p;
}

// Parse quoted string value (no escapes supported)
static int parse_quoted_string(const char **p, char *buf, size_t maxlen) {
    const char *pos = *p;
    pos = skip_whitespace(pos);
    if (*pos != '"') return 0;
    pos++;
    size_t i = 0;
    while (*pos && *pos != '"' && i + 1 < maxlen) {
        buf[i++] = *pos++;
    }
    if (*pos != '"') return 0;
    buf[i] = '\0';
    pos++;
    *p = pos;
    return 1;
}

// Very simple JSON parser for services array
static int parse_services_json(const char *json) {
    const char *p = json;
    p = strstr(p, "\"services\"");
    if (!p) {
        fprintf(stderr, "JSON parse error: no \"services\" key\n");
        return 0;
    }
    p = strchr(p, '[');
    if (!p) {
        fprintf(stderr, "JSON parse error: no array for \"services\"\n");
        return 0;
    }
    p++; // move past '['

    service_count = 0;

    while (*p && service_count < MAX_SERVICES) {
        p = skip_whitespace(p);
        if (*p == ']') {
            // End of services array
            p++;
            break;
        }
        if (*p != '{') {
            fprintf(stderr, "JSON parse error: expected '{' for service object\n");
            return 0;
        }
        p++; // skip '{'
        char name[MAX_NAME_LEN] = "";
        char command[MAX_CMD_LEN] = "";
        int got_name = 0, got_command = 0;

        while (*p && *p != '}') {
            p = skip_whitespace(p);
            if (strncmp(p, "\"name\"", 6) == 0) {
                p += 6;
                p = skip_whitespace(p);
                if (*p != ':') {
                    fprintf(stderr, "JSON parse error: expected ':' after \"name\"\n");
                    return 0;
                }
                p++;
                if (!parse_quoted_string(&p, name, sizeof(name))) {
                    fprintf(stderr, "JSON parse error: invalid string for \"name\"\n");
                    return 0;
                }
                got_name = 1;
            } else if (strncmp(p, "\"command\"", 9) == 0) {
                p += 9;
                p = skip_whitespace(p);
                if (*p != ':') {
                    fprintf(stderr, "JSON parse error: expected ':' after \"command\"\n");
                    return 0;
                }
                p++;
                if (!parse_quoted_string(&p, command, sizeof(command))) {
                    fprintf(stderr, "JSON parse error: invalid string for \"command\"\n");
                    return 0;
                }
                got_command = 1;
            } else {
                // Skip unknown keys, move to next ','
                while (*p && *p != ',' && *p != '}') p++;
            }
            p = skip_whitespace(p);
            if (*p == ',') p++;
        }
        if (*p != '}') {
            fprintf(stderr, "JSON parse error: expected '}' at end of service object\n");
            return 0;
        }
        p++;
        // Store service
        if (got_name && got_command) {
            strncpy(services[service_count].name, name, MAX_NAME_LEN - 1);
            strncpy(services[service_count].command, command, MAX_CMD_LEN - 1);
            services[service_count].pid = 0;
            service_count++;
        } else {
            fprintf(stderr, "JSON parse error: service missing name or command\n");
            return 0;
        }
        p = skip_whitespace(p);
        if (*p == ',') p++;
    }
    return 1;
}

// Split command line into argv for exec
static int split_command_to_argv(const char *command, char *argv[], int max_args) {
    int argc = 0;
    char *cmdcopy = strdup(command);
    if (!cmdcopy) return 0;

    char *token = strtok(cmdcopy, " ");
    while (token && argc < max_args - 1) {
        argv[argc++] = strdup(token);
        token = strtok(NULL, " ");
    }
    argv[argc] = NULL;
    free(cmdcopy);
    return argc;
}

static void free_argv(char *argv[], int argc) {
    for (int i = 0; i < argc; i++) {
        free(argv[i]);
    }
}

// Start a single service by forking and exec the shell command
static int start_service(Service *service) {
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return -1;
    }
    if (pid == 0) {
        // Child process
        // Parse command into argv
        char *argv[64];
        int argc = split_command_to_argv(service->command, argv, 64);
        if (argc == 0) {
            fprintf(stderr, "Invalid command for service %s\n", service->name);
            exit(1);
        }
        // Execute command
        execvp(argv[0], argv);
        perror("execvp failed");
        free_argv(argv, argc);
        exit(1);
    }
    // Parent process
    service->pid = pid;
    
    return 0;
}

static void reap_children() {
    int status;
    pid_t pid;

    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        for (int i = 0; i < service_count; i++) {
            if (services[i].pid == pid) {
                printf("Service %s (PID %d) exited with status %d\n",
                       services[i].name, (int)pid, WEXITSTATUS(status));
                // Reset pid to 0 to indicate not running
                services[i].pid = 0;
                break;
            }
        }
    }
}

static volatile sig_atomic_t exit_signal_received = 0;

static void sigterm_handler(int signum) {
    (void)signum;
    exit_signal_received = 1;
}

int main(void) {
    // Setup signal handler for termination (simulate shutdown)
    struct sigaction sa;
    sa.sa_handler = sigterm_handler;
    sa.sa_flags = 0;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);

    const char *service_json_path = "/etc/init.d/services.json";
    char *json_content = read_file(service_json_path);
    if (!json_content) {
        fprintf(stderr, "Failed to read JSON configuration\n");
        return 1;
    }
    if (!parse_services_json(json_content)) {
        fprintf(stderr, "Failed to parse JSON configuration\n");
        free(json_content);
        return 1;
    }
    free(json_content);
    // Start all services
    for (int i = 0; i < service_count; i++) {
        if (start_service(&services[i]) != 0) {
            fprintf(stderr, "Failed to start service: %s\n", services[i].name);
        }
    }
    // Optionally reap children before handover
    reap_children();
    // Handover to real init (finit)
    if (setuid(0) == -1) {
        perror("Failed to set UID to root");
        return 1;
    }
    const char *openrc_init_script = "/sbin/rc";
    char *openrc_argv[] = {(char*)openrc_init_script, NULL};
    execv(openrc_init_script, openrc_argv);
    // If execv fails, print an error message
    perror("execv failed to start OpenRC");
    fprintf(stderr, "Failed to start OpenRC.  Ensure it is installed and the path is correct.\n");
    return 1;
}

