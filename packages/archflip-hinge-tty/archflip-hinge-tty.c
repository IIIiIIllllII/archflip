#define _GNU_SOURCE
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/vt.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <glob.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

struct panel {
    const char *connector, *power, *hook;
    int vt;
    uint32_t width, height;
};

static struct panel main_panel = { .connector = "DSI-1", .vt = 1 };
static struct panel cover_panel = { .connector = "DSI-2", .vt = 2 };
static const char *card = "/dev/dri/card0", *evpath, *evname;
static const char *fb_device = "/dev/fb0";
static bool dry_run;
static int simulated = -1;

static void usage(FILE *out)
{
    fputs("archflip-hinge-tty [--evdev-path NODE] [--evdev-name NAME]\n"
          "  [--main-vt N] [--cover-vt N] [--drm-card /dev/dri/cardN]\n"
          "  [--fb-device /dev/fb0] [--main-res WxH] [--cover-res WxH]\n"
          "  [--main-connector NAME] [--cover-connector NAME]\n"
          "  [--main-power SYSFS_ATTR] [--cover-power SYSFS_ATTR]\n"
          "  [--on-unfold /path/to/program] [--on-fold /path/to/program]\n"
          "  [--dry-run] [--simulate 0|1]\n"
          "Dry-run monitors input and logs actions. Simulation logs one state offline.\n", out);
}

static int vt_number(const char *s)
{
    char *end;
    long n = strtol(s, &end, 10);
    return *s && !*end && n >= 1 && n <= MAX_NR_CONSOLES ? (int)n : 0;
}

static bool dimension(const char *s, char **end, uint32_t *value)
{
    if (*s < '0' || *s > '9')
        return false;
    errno = 0;
    unsigned long n = strtoul(s, end, 10);
    if (errno || !n || n > UINT32_MAX)
        return false;
    *value = (uint32_t)n;
    return true;
}

static bool resolution(const char *s, struct panel *panel)
{
    char *end;
    return dimension(s, &end, &panel->width) && *end == 'x' &&
           dimension(end + 1, &end, &panel->height) && !*end;
}

static bool options(int argc, char **argv)
{
    static const struct option opts[] = {
        {"evdev-path", 1, NULL, 'p'}, {"evdev-name", 1, NULL, 'n'},
        {"main-vt", 1, NULL, 'm'}, {"cover-vt", 1, NULL, 'c'},
        {"drm-card", 1, NULL, 'd'}, {"main-connector", 1, NULL, 'M'},
        {"cover-connector", 1, NULL, 'C'}, {"main-power", 1, NULL, 'P'},
        {"cover-power", 1, NULL, 'Q'}, {"on-unfold", 1, NULL, 'u'},
        {"on-fold", 1, NULL, 'f'}, {"simulate", 1, NULL, 's'},
        {"fb-device", 1, NULL, 'b'}, {"main-res", 1, NULL, 'R'},
        {"cover-res", 1, NULL, 'r'},
        {"dry-run", 0, NULL, 'D'}, {"help", 0, NULL, 'h'}, {0}
    };
    int ch;
    while ((ch = getopt_long(argc, argv, "", opts, NULL)) != -1) {
        switch (ch) {
        case 'p': evpath = optarg; break;
        case 'n': evname = optarg; break;
        case 'm': main_panel.vt = vt_number(optarg); break;
        case 'c': cover_panel.vt = vt_number(optarg); break;
        case 'd': card = optarg; break;
        case 'b': fb_device = optarg; break;
        case 'R':
        case 'r':
            if (!resolution(optarg, ch == 'R' ? &main_panel : &cover_panel))
                return false;
            break;
        case 'M': main_panel.connector = optarg; break;
        case 'C': cover_panel.connector = optarg; break;
        case 'P': main_panel.power = optarg; break;
        case 'Q': cover_panel.power = optarg; break;
        case 'u': main_panel.hook = optarg; break;
        case 'f': cover_panel.hook = optarg; break;
        case 's':
            if (strcmp(optarg, "0") && strcmp(optarg, "1"))
                return false;
            simulated = optarg[0] - '0';
            dry_run = true;
            break;
        case 'D': dry_run = true; break;
        case 'h': usage(stdout); exit(0);
        default: return false;
        }
    }
    return optind == argc && main_panel.vt && cover_panel.vt &&
           main_panel.vt != cover_panel.vt && *main_panel.connector &&
           *cover_panel.connector && !strchr(main_panel.connector, '/') &&
           !strchr(cover_panel.connector, '/') &&
           strcmp(main_panel.connector, cover_panel.connector);
}

static int open_lid(const char *path)
{
    unsigned long bits = 0; /* SW_LID is in the first native word. */
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    if (ioctl(fd, EVIOCGBIT(EV_SW, sizeof(bits)), &bits) >= 0) {
        if (bits & (1UL << SW_LID))
            return fd;
        errno = ENODEV;
    }
    int error = errno;
    close(fd);
    errno = error;
    return -1;
}

static int discover(void)
{
    if (evpath) {
        int fd = open_lid(evpath);
        if (fd < 0)
            perror(evpath);
        return fd;
    }
    glob_t nodes = {0};
    int best = -1;
    size_t selected = 0;
    if (glob("/dev/input/event*", 0, NULL, &nodes) == 0) {
        for (size_t i = 0; i < nodes.gl_pathc; i++) {
            int fd = open_lid(nodes.gl_pathv[i]);
            if (fd < 0)
                continue;
            char name[256] = {0};
            bool match = !evname || (ioctl(fd, EVIOCGNAME(sizeof(name)-1), name) >= 0 &&
                                     strcmp(name, evname) == 0);
            if (best < 0 || match) {
                if (best >= 0)
                    close(best);
                best = fd;
                selected = i;
            } else {
                close(fd);
            }
            if (match)
                break;
        }
    }
    if (best >= 0)
        fprintf(stderr, "Monitoring %s\n", nodes.gl_pathv[selected]);
    else
        fputs("No readable evdev device with SW_LID found\n", stderr);
    globfree(&nodes);
    return best;
}

static int lid_state(int fd)
{
    unsigned long bits = 0;
    if (ioctl(fd, EVIOCGSW(sizeof(bits)), &bits) < 0) {
        perror("EVIOCGSW");
        return -1;
    }
    return !!(bits & (1UL << SW_LID));
}

static int dpms(int fd, const char *dir, bool on)
{
    char *path;
    if (asprintf(&path, "%s/connector_id", dir) < 0)
        return -1;
    FILE *file = fopen(path, "r");
    free(path);
    if (!file)
        return -1;
    struct drm_mode_obj_get_properties props = { .obj_type = DRM_MODE_OBJECT_CONNECTOR };
    int parsed = fscanf(file, "%u", &props.obj_id);
    fclose(file);
    if (parsed != 1) {
        errno = EINVAL;
        return -1;
    }
    if (ioctl(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &props) < 0)
        return -1;
    uint32_t count = props.count_props;
    uint32_t *ids = calloc(count, sizeof(*ids));
    uint64_t *values = calloc(count, sizeof(*values));
    int error = ENOMEM;
    if (ids && values) {
        props.props_ptr = (uintptr_t)ids;
        props.prop_values_ptr = (uintptr_t)values;
        if (ioctl(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &props) < 0)
            error = errno;
        else if (props.count_props > count)
            error = EAGAIN;
        else {
            error = ENOENT;
            for (uint32_t i = 0; i < props.count_props; i++) {
                struct drm_mode_get_property prop = { .prop_id = ids[i] };
                if (ioctl(fd, DRM_IOCTL_MODE_GETPROPERTY, &prop) < 0) {
                    error = errno;
                    continue;
                }
                if (strcmp(prop.name, "DPMS") == 0) {
                    struct drm_mode_connector_set_property set = {
                        .connector_id = props.obj_id, .prop_id = ids[i],
                        .value = on ? DRM_MODE_DPMS_ON : DRM_MODE_DPMS_OFF
                    };
                    error = ioctl(fd, DRM_IOCTL_MODE_SETPROPERTY, &set) < 0 ? errno : 0;
                    break;
                }
            }
        }
    }
    free(values);
    free(ids);
    errno = error;
    return error ? -1 : 0;
}

static void power(const struct panel *panel, bool on)
{
    const char *base = strrchr(card, '/');
    char *dir;
    if (asprintf(&dir, "/sys/class/drm/%s-%s", base ? base + 1 : card,
                 panel->connector) < 0) {
        perror("connector path");
        return;
    }
    int fd = open(card, O_RDWR | O_CLOEXEC);
    bool ok = fd >= 0 && dpms(fd, dir, on) == 0;
    int error = errno;
    if (fd >= 0)
        close(fd);
    if (!ok) {
        fprintf(stderr, "%s %s DPMS: %s%s; trying sysfs\n", card, panel->connector,
                strerror(error), error == EACCES || error == EPERM || error == EBUSY
                ? " (DRM master may be held)" : "");
        char *local = NULL;
        const char *attr = panel->power;
        if (!attr) {
            if (asprintf(&local, "%s/backlight/bl_power", dir) < 0) {
                perror("backlight path");
                free(dir);
                return;
            }
            attr = local;
        }
        if (attr) {
            fd = open(attr, O_WRONLY | O_CLOEXEC);
            if (fd >= 0) {
                ssize_t n = write(fd, on ? "0\n" : "4\n", 2);
                if (n < 0)
                    perror(attr);
                else if (n != 2)
                    fprintf(stderr, "%s: short sysfs write\n", attr);
                close(fd);
            } else {
                fprintf(stderr, "%s: %s; check --%s-power\n", attr, strerror(errno),
                        panel == &main_panel ? "main" : "cover");
            }
        }
        free(local);
    }
    free(dir);
}

static void resize_fb(const struct panel *panel)
{
    if (!panel->width)
        return;
    int fd = open(fb_device, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        perror(fb_device);
        return;
    }
    struct fb_var_screeninfo var;
    if (ioctl(fd, FBIOGET_VSCREENINFO, &var) < 0) {
        fprintf(stderr, "%s FBIOGET_VSCREENINFO: %s\n", fb_device, strerror(errno));
    } else {
        var.xres = panel->width < var.xres_virtual ? panel->width : var.xres_virtual;
        var.yres = panel->height < var.yres_virtual ? panel->height : var.yres_virtual;
        var.xoffset = 0;
        var.yoffset = 0;
        var.activate = FB_ACTIVATE_NOW;
        if (ioctl(fd, FBIOPUT_VSCREENINFO, &var) < 0)
            fprintf(stderr, "%s FBIOPUT_VSCREENINFO %ux%u: %s\n",
                    fb_device, var.xres, var.yres, strerror(errno));
    }
    close(fd);
}

static void run_hook(const char *path)
{
    pid_t pid = fork();
    if (!pid) {
        char *const args[] = { (char *)path, NULL };
        execv(path, args);
        perror(path);
        _exit(127);
    }
    if (pid < 0) {
        perror("fork");
        return;
    }
    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno == EINTR)
            continue;
        perror("waitpid");
        return;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status))
        fprintf(stderr, "Hook %s failed (wait status %#x)\n", path, status);
}

static void apply(int folded)
{
    const struct panel *active = folded ? &cover_panel : &main_panel;
    const struct panel *inactive = folded ? &main_panel : &cover_panel;
    fprintf(stderr, "%s%s tty%d %s=off %s=on hook=%s\n", dry_run ? "dry-run " : "",
            folded ? "fold" : "unfold", active->vt, inactive->connector,
            active->connector, active->hook ? active->hook : "(none)");
    if (dry_run) {
        if (active->width)
            fprintf(stderr, "dry-run %s %ux%u\n", fb_device, active->width, active->height);
        return;
    }
    int tty = open("/dev/tty0", O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (tty < 0)
        perror("/dev/tty0");
    else {
        if (ioctl(tty, VT_ACTIVATE, active->vt) < 0)
            perror("VT_ACTIVATE");
        else if (ioctl(tty, VT_WAITACTIVE, active->vt) < 0)
            perror("VT_WAITACTIVE");
        close(tty);
    }
    resize_fb(active);
    power(inactive, false);
    power(active, true);
    if (active->hook)
        run_hook(active->hook);
}

static int monitor(int fd)
{
    int state = lid_state(fd);
    if (state < 0)
        return 1;
    apply(state);
    struct pollfd pollfd = { .fd = fd, .events = POLLIN };
    bool dropped = false;
    for (;;) {
        if (poll(&pollfd, 1, -1) < 0) {
            if (errno == EINTR)
                continue;
            perror("poll");
            return 1;
        }
        if (pollfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            fputs("Hinge device disconnected or unavailable\n", stderr);
            return 1;
        }
        struct input_event events[32];
        ssize_t n = read(fd, events, sizeof(events));
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0 || (size_t)n % sizeof(*events)) {
            if (n < 0)
                perror("read hinge events");
            else
                fputs("Incomplete evdev stream\n", stderr);
            return 1;
        }
        for (size_t i = 0; i < (size_t)n / sizeof(*events); i++) {
            struct input_event *e = &events[i];
            int next;
            if (e->type == EV_SYN && e->code == SYN_DROPPED) {
                dropped = true;
                continue;
            }
            if (dropped) {
                if (e->type != EV_SYN || e->code != SYN_REPORT)
                    continue;
                dropped = false;
                next = lid_state(fd);
                if (next < 0)
                    return 1;
            } else if (e->type == EV_SW && e->code == SW_LID &&
                       (e->value == 0 || e->value == 1)) {
                next = e->value;
            } else {
                continue;
            }
            if (next != state) {
                state = next;
                apply(state);
            }
        }
    }
}

int main(int argc, char **argv)
{
    if (!options(argc, argv)) {
        usage(stderr);
        return 2;
    }
    if (simulated >= 0) {
        apply(simulated);
        return 0;
    }
    int fd = discover();
    if (fd < 0)
        return 1;
    int result = monitor(fd);
    close(fd);
    return result;
}
