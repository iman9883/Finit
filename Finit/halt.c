#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <errno.h>

int main() {
    if (geteuid() != 0) {
        fprintf(stderr, "Error: Need root privileges\n");
        return 1;
    }

    const char *state = "mem";  // "mem" = suspend-to-RAM, "standby" = light sleep, "disk" = hibernate
    const char *path = "/sys/power/state";

    int fd = open(path, O_WRONLY);
    if (fd < 0) {
        perror("Failed to open /sys/power/state");
        fprintf(stderr, "Ensure sysfs is mounted at /sys and kernel supports suspend\n");
        return 1;
    }

    if (write(fd, state, strlen(state)) < 0) {
        perror("Failed to write to /sys/power/state");
        close(fd);
        return 1;
    }

    close(fd);
    return 0;
}