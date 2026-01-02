/*
 * FarazOS Rescue Shell – ncurses TUI
 * Complete single-file edition
 * Features:
 *  – sub-menus, virus-list after scan, reboot/power-off
 *  – user-picker for “Change Password”
 *  – after “Detect Other OS” ➜ ask to update GRUB
 *  – “Reload All Drivers” top-level item
 * gcc -o repair-menu repair-menu.c -lncurses -std=c99
 * 
 * (WARNING) that code not completed 
 * 
 */
#define _GNU_SOURCE        /* strdup */
#define _POSIX_C_SOURCE 200809L  /* popen/pclose */
#include <ncurses.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <ctype.h>
#include <stdbool.h>
#include <pwd.h>

typedef struct {
    const char *name;      /* menu text */
    const char *cmd;       /* shell command that will be executed */
} item_t;

#define TITLE  "FarazOS Rescue Shell"
#define HEIGHT 34
#define WIDTH  80
#define MAX_VIRUSES 2048
#define MAX_USERS   256

/* ---------------------- virus list ------------------------------------- */
static char *virus_list[MAX_VIRUSES];
static int   virus_count = 0;
static void free_virus_list(void)
{
    for (int i = 0; i < virus_count; ++i) { free(virus_list[i]); virus_list[i] = NULL; }
    virus_count = 0;
}
static void add_virus_line(const char *line)
{
    if (virus_count < MAX_VIRUSES) virus_list[virus_count++] = strdup(line);
}

/* ---------------------- user list -------------------------------------- */
static char *user_list[MAX_USERS];
static int   user_count = 0;
static void load_users(void)
{
    /* free old list */
    for (int i = 0; i < user_count; ++i) { free(user_list[i]); user_list[i] = NULL; }
    user_count = 0;

    FILE *f = fopen("/etc/passwd", "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof(line), f) && user_count < MAX_USERS) {
        char *p;
        char *name = strtok_r(line, ":", &p);
        if (!name) continue;
        char *uid_str = strtok_r(NULL, ":", &p);
        if (!uid_str) continue;
        unsigned long uid = strtoul(uid_str, NULL, 10);
        char *shell = NULL;
        for (int i = 0; i < 6; ++i) shell = strtok_r(NULL, ":", &p);
        if (!shell) continue;
        /* keep only interactive human users */
        if (uid >= 1000 && uid <= 59999 &&
            (strstr(shell, "/bash") || strstr(shell, "/sh") ||
             strstr(shell, "/zsh")  || strstr(shell, "/fish")))
        {
            user_list[user_count++] = strdup(name);
        }
    }
    fclose(f);
}

/* ---------------------- generic yes/no --------------------------------- */
static bool yesno(const char *question)
{
    int ch;
    WINDOW *w = newwin(7, 50, (LINES-7)/2, (COLS-50)/2);
    keypad(w, TRUE);
    bool sel = true; /* true = Yes */
    while (1) {
        werase(w); box(w,0,0);
        mvwprintw(w, 2, 2, "%s", question);
        mvwprintw(w, 4, 10, "[Y]es  [N]o");
        mvwprintw(w, 4, 10 + (sel?0:6), "%s", sel?"Yes":"No");
        wattron(w, A_REVERSE);
        mvwprintw(w, 4, 10 + (sel?0:6), "%s", sel?"Yes":"No");
        wattroff(w, A_REVERSE);
        wrefresh(w);
        ch = wgetch(w);
        if (ch=='y'||ch=='Y') { delwin(w); return true; }
        if (ch=='n'||ch=='N') { delwin(w); return false; }
        if (ch==KEY_LEFT||ch==KEY_RIGHT) sel = !sel;
        if (ch==10) { delwin(w); return sel; } /* Enter */
        if (ch==27) { delwin(w); return false; }
    }
}

/* ---------------------- run command ------------------------------------ */
static void run_cmd(const char *cmd);

/* ---------------------- virus result + reboot/poweroff ----------------- */
static void scan_and_capture_viruses(void)
{
    free_virus_list();
    def_prog_mode(); endwin();
    printf("\n[FarazOS] Running: sudo clamscan -r /\n");
    FILE *pp = popen("sudo clamscan -r / 2>&1", "r");
    if (!pp) { perror("popen"); goto done; }
    char buf[512];
    while (fgets(buf, sizeof(buf), pp)) {
        fputs(buf, stdout);
        if (strstr(buf, "FOUND")) add_virus_line(buf);
    }
    pclose(pp);
done:
    printf("\n[FarazOS] Scan complete – press Enter to see results.\n");
    while (getchar() != '\n');
    reset_prog_mode(); refresh();
}
static int virus_result_menu(void)
{
    WINDOW *w = newwin(HEIGHT, WIDTH, (LINES-HEIGHT)/2, (COLS-WIDTH)/2);
    keypad(w, TRUE);
    const char *opts[] = { " Back ", " Reboot ", " Power-off " };
    int sel = 0, ch, n = 3;
    while (1) {
        werase(w); box(w,0,0);
        mvwprintw(w, 1, (WIDTH-strlen("Virus scan results"))/2, "Virus scan results");
        mvwaddch(w, 2, 0, ACS_LTEE); mvwhline(w, 2, 1, ACS_HLINE, WIDTH-2);
        mvwaddch(w, 2, WIDTH-1, ACS_RTEE);
        if (virus_count == 0)
            mvwprintw(w, 4, 4, "No infected files found.");
        else {
            mvwprintw(w, 4, 4, "Infected files (%d):", virus_count);
            for (int i = 0; i < virus_count && i < HEIGHT-10; ++i)
                mvwprintw(w, 5+i, 6, "%s", virus_list[i]);
        }
        int xoff = (WIDTH - (n*10))/2;
        for (int i = 0; i < n; ++i) {
            if (i == sel) wattron(w, A_REVERSE);
            mvwprintw(w, HEIGHT-4, xoff + i*10, "%s", opts[i]);
            if (i == sel) wattroff(w, A_REVERSE);
        }
        wrefresh(w);
        ch = wgetch(w);
        if (ch == KEY_LEFT)  sel = (sel==0)?n-1:sel-1;
        if (ch == KEY_RIGHT) sel = (sel==n-1)?0:sel+1;
        if (ch == 10) { delwin(w); return sel; }
        if (ch == 27) { delwin(w); return 0; }
    }
}

/* ---------------------- user picker ------------------------------------ */
static int pick_user(void)
{
    load_users();
    if (user_count == 0) { beep(); return -1; }
    int h = 0, ch;
    WINDOW *w = newwin(HEIGHT, WIDTH, (LINES-HEIGHT)/2, (COLS-WIDTH)/2);
    keypad(w, TRUE);
    while (1) {
        werase(w); box(w,0,0);
        mvwprintw(w, 1, (WIDTH-strlen("Select user"))/2, "Select user");
        mvwaddch(w, 2, 0, ACS_LTEE); mvwhline(w, 2, 1, ACS_HLINE, WIDTH-2);
        mvwaddch(w, 2, WIDTH-1, ACS_RTEE);
        for (int i = 0; i < user_count; i++) {
            if (i == h) wattron(w, A_REVERSE);
            mvwprintw(w, 4+i, 4, "%s", user_list[i]);
            if (i == h) wattroff(w, A_REVERSE);
        }
        mvwprintw(w, HEIGHT-2, 2, "Enter=change  Esc=back");
        wrefresh(w);
        ch = wgetch(w);
        if (ch == KEY_UP)      h = (h==0)?user_count-1:h-1;
        if (ch == KEY_DOWN)    h = (h==user_count-1)?0:h+1;
        if (ch == 10) { delwin(w); return h; }
        if (ch == 27) { delwin(w); return -1; }
    }
}

/* ---------------------- sub-menu picker -------------------------------- */
static const item_t *pick_submenu(const char *title, const item_t *items)
{
    int n = 0; while (items[n].name) ++n;
    int h = 0, ch;
    WINDOW *w = newwin(HEIGHT, WIDTH, (LINES-HEIGHT)/2, (COLS-WIDTH)/2);
    keypad(w, TRUE);
    while (1) {
        werase(w); box(w,0,0);
        mvwprintw(w, 1, (WIDTH-strlen(title))/2, "%s", title);
        mvwaddch(w, 2, 0, ACS_LTEE); mvwhline(w, 2, 1, ACS_HLINE, WIDTH-2);
        mvwaddch(w, 2, WIDTH-1, ACS_RTEE);
        for (int i = 0; i < n; i++) {
            if (i == h) wattron(w, A_REVERSE);
            mvwprintw(w, 4+i, 4, "%s", items[i].name);
            if (i == h) wattroff(w, A_REVERSE);
        }
        mvwprintw(w, HEIGHT-2, 2, "Command: %s", items[h].cmd?items[h].cmd:"<none>");
        wrefresh(w);
        ch = wgetch(w);
        if (ch == KEY_UP)      h = (h==0)?n-1:h-1;
        if (ch == KEY_DOWN)    h = (h==n-1)?0:h+1;
        if (ch == 10) { delwin(w); return &items[h]; }
        if (ch == 27) { delwin(w); return NULL; }
    }
}

/* ---------------------- command runner --------------------------------- */
static void run_cmd(const char *cmd)
{
    if (!cmd) return;
    /* ---- virus scan special ****/
    if (strcmp(cmd, "@@VIRUS@@") == 0) {
        scan_and_capture_viruses();
        int act = virus_result_menu();
        if (act == 1) system("sudo reboot");
        if (act == 2) system("sudo poweroff");
        free_virus_list();
        return;
    }
    /* ---- change password special ****/
    else if (strcmp(cmd, "@@CHPASS@@") == 0) {
        /* ---- ask for username ---- */
        char username[64];
        def_prog_mode(); endwin();
        printf("\n[FarazOS] Change password – enter username: ");
        fflush(stdout);
        if (!fgets(username, sizeof(username), stdin)) {
            reset_prog_mode(); refresh();
            return;
        }
        /* strip trailing newline / spaces */
        username[strcspn(username, "\r\n")] = 0;
        for (char *p = username + strlen(username) - 1;
             p >= username && isspace(*p); *p-- = 0) {}

        /* ---- verify account exists ---- */
        if (getpwnam(username) == NULL) {
            printf("[FarazOS] user '%s' does not exist – press Enter.\n", username);
            while (getchar() != '\n');
            reset_prog_mode(); refresh();
            return;
        }

        /* ---- run passwd via pkexec (no sudo stdin mess) ---- */
        char run[256];
        snprintf(run, sizeof(run),
                 "pkexec passwd %s 2>&1 </dev/tty", username);
        printf("[FarazOS] changing password for user: %s\n\n", username);
        int rc = system(run);
        printf("\n[FarazOS] passwd returned %d – press Enter to continue.\n", rc);
        while (getchar() != '\n');
        reset_prog_mode(); refresh();
        return;
    }
    /* ---- detect-other-os special ****/
    if (strcmp(cmd, "@@DETECTOS@@") == 0) {
        def_prog_mode(); endwin();
        printf("\n[FarazOS] Running: sudo os-prober\n");
        system("sudo os-prober");
        reset_prog_mode(); refresh();
        if (yesno("Update GRUB now?"))
            run_cmd("sudo update-grub");
        return;
    }
    /* ---- reload all drivers special ****/
    if (strcmp(cmd, "@@RELOADDRV@@") == 0) {
        def_prog_mode(); endwin();
        printf("\n[FarazOS] Reloading all drivers …\n");
        system("sudo find /sys/bus -name drivers_autoprobe -exec echo 0 {} \\; 2>/dev/null");
        system("lsmod | tail -n +2 | awk '{print $1}' | tac | xargs -r sudo modprobe -r");
        system("sudo find /sys/bus -name drivers_autoprobe -exec echo 1 {} \\; 2>/dev/null");
        system("sudo modprobe -a $(lsmod | tail -n +2 | awk '{print $1}') 2>/dev/null");
        printf("\n[FarazOS] Done – press Enter.\n");
        while (getchar() != '\n');
        reset_prog_mode(); refresh();
        return;
    }
    /* ---- normal command ****/
    def_prog_mode(); endwin();
    printf("\n[FarazOS] executing: %s\n\n", cmd);
    int rc = system(cmd);
    printf("\n[FarazOS] exit code %d – press Enter to return.\n", rc);
    while (getchar() != '\n');
    reset_prog_mode(); refresh();
}

/* ---------------------- data tables ------------------------------------ */
static const item_t gpu_items[] = {
    {"glxgears (basic)",      "glxgears"},
    {"glmark2 (benchmark)",   "glmark2"},
    {"nvidia-smi",            "nvidia-smi"},
    {NULL,NULL}
};
static const item_t ram_items[] = {
    {"memtester 512M",        "sudo memtester 512M 1"},
    {NULL,NULL}
};
static const item_t cpu_items[] = {
    {"stress-ng 60s",         "stress-ng --cpu 0 --timeout 60s"},
    {"7-zip benchmark",       "7z b"},
    {NULL,NULL}
};
static const item_t disk_items[] = {
    {"fsck root (force)",     "sudo fsck -f /dev/sda1"},
    {"badblocks RO",          "sudo badblocks -sv /dev/sda"},
    {"smartctl short",        "sudo smartctl -t short /dev/sda"},
    {"Edit partitions",       "sudo gparted"},
    {"Re-detect disks",       "echo 1 | sudo tee /sys/bus/pci/rescan"},
    {"Reload drivers",        "sudo modprobe -r ahci && sudo modprobe ahci"},
    {NULL,NULL}
};
static const item_t net_items[] = {
    {"restart NetworkManager","sudo systemctl restart NetworkManager"},
    {"ping 8.8.8.8",          "ping -c 4 8.8.8.8"},
    {NULL,NULL}
};

static const item_t top_items[] = {
    {"Change Password",                 "@@CHPASS@@"},
    {"Test GPU",                        NULL}, /* 1 -> gpu */
    {"Test VRAM",                       "vramtest"},
    {"Test CPU",                        NULL}, /* 3 -> cpu */
    {"Test RAM",                        NULL}, /* 4 -> ram */
    {"Test System Temperature",         "sensors"},
    {"Update Bootloader",               "sudo update-grub"},
    {"Verify System Files",             "sudo debsums -cs"},
    {"Repair System Files",             "sudo apt -f install --reinstall $(dpkg -S $(sudo debsums -c) 2>/dev/null | cut -d: -f1 | sort -u)"},
    {"Repair Bad Sector",               NULL}, /* 9  -> disk */
    {"Repair Disk",                     NULL}, /* 10 -> disk */
    {"Check for Virus",                 "@@VIRUS@@"},
    {"Update System",                   "sudo apt update && sudo apt upgrade -y"},
    {"Report System Problem",           "ubuntu-bug"},
    {"Repair Network",                  NULL}, /* 14 -> net */
    {"Connect to Network",              "nmtui"},
    {"Reinstall System Files",          "sudo apt install --reinstall base-files"},
    {"Change Boot Options",             "sudo nano /etc/default/grub"},
    {"Change GRUB Theme",               "sudo nano /etc/grub.d/05_debian_theme"},
    {"Automatic Repair",                "sudo apt -f install"},
    {"Detect Other OS",                 "@@DETECTOS@@"},
    {"Reinstall Compatibility Layers",  "sudo apt install --reinstall wine"},
    {"Start xfce4 with Xorg (no Vulkan)","sudo systemctl start gdm3 || startx /usr/bin/startxfce4"},
    {"Reload All Drivers",              "@@RELOADDRV@@"},
    {"Exit",                            "exit"}
};
static const int n_top = sizeof(top_items)/sizeof(item_t);

static const struct { int idx; const char *title; const item_t *items; } submap[] = {
    {1,  "GPU Tests",       gpu_items},
    {3,  "CPU Tests",       cpu_items},
    {4,  "RAM Tests",       ram_items},
    {9,  "Disk / Bad-Sector",disk_items},
    {10, "Disk / Bad-Sector",disk_items},
    {14, "Network Tools",   net_items},
    {-1, NULL, NULL}
};

/* ---------------------- main driver ------------------------------------ */
int main(void)
{
    initscr(); cbreak(); noecho(); keypad(stdscr,TRUE); curs_set(0);
    int h = 0, ch;
    WINDOW *w = newwin(HEIGHT, WIDTH, (LINES-HEIGHT)/2, (COLS-WIDTH)/2);
    keypad(w, TRUE);
    while (1) {
        werase(w); box(w,0,0);
        mvwprintw(w, 1, (WIDTH-strlen(TITLE))/2, "%s", TITLE);
        mvwaddch(w, 2, 0, ACS_LTEE); mvwhline(w, 2, 1, ACS_HLINE, WIDTH-2);
        mvwaddch(w, 2, WIDTH-1, ACS_RTEE);
        for (int i = 0; i < n_top; i++) {
            if (i == h) wattron(w, A_REVERSE);
            mvwprintw(w, 4+i, 4, "%s", top_items[i].name);
            if (i == h) wattroff(w, A_REVERSE);
        }
        const char *cmd = top_items[h].cmd;
        if (!cmd && h==1)  cmd = "<GPU sub-menu>";
        if (!cmd && h==3)  cmd = "<CPU sub-menu>";
        if (!cmd && h==4)  cmd = "<RAM sub-menu>";
        if (!cmd && (h==9||h==10)) cmd = "<Disk sub-menu>";
        if (!cmd && h==14) cmd = "<Network sub-menu>";
        mvwprintw(w, HEIGHT-2, 2, "Command: %s", cmd?cmd:"<none>");
        wrefresh(w);

        ch = wgetch(w);
        if (ch == KEY_UP)      h = (h==0)?n_top-1:h-1;
        if (ch == KEY_DOWN)    h = (h==n_top-1)?0:h+1;
        if (ch == 27) break; /* Esc */
        if (ch == 10) { /* Enter */
            if (h == n_top-1) break; /* Exit */
            const char *cmd = top_items[h].cmd;
            int sub = -1;
            for (int j = 0; submap[j].idx != -1; ++j)
                if (submap[j].idx == h) { sub = j; break; }
            if (sub != -1) {
                const item_t *it = pick_submenu(submap[sub].title, submap[sub].items);
                if (it) run_cmd(it->cmd);
            } else {
                run_cmd(cmd);
            }
        }
    }
    delwin(w); endwin(); return 0;
}