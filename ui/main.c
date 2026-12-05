#define _POSIX_C_SOURCE 200809L
#include "desktop.h"
#include "terminal.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#ifndef __linux__
static uint32_t pixels[DESKTOP_HEIGHT][DESKTOP_WIDTH];
/* Render the initial desktop as a PPM image on hosts without Linux devices. */
int main(void)
{
    if (!desktop_renderer_open(DESKTOP_WIDTH, DESKTOP_HEIGHT)) return 1;
    Desktop desktop;
    desktop_init(&desktop);
    desktop_render(&desktop, pixels[0]);
    printf("P6\n%d %d\n255\n", DESKTOP_WIDTH, DESKTOP_HEIGHT);
    for (int y = 0; y < DESKTOP_HEIGHT; y++)
        for (int x = 0; x < DESKTOP_WIDTH; x++) {
            uint32_t rgb = pixels[y][x];
            const unsigned char bytes[] = {rgb >> 16, rgb >> 8, rgb};
            if (fwrite(bytes, sizeof bytes, 1, stdout) != 1) return 1;
        }
    desktop_renderer_close();
    return fflush(stdout) != 0;
}
#else
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <poll.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

struct screen {
    struct fb_var_screeninfo var;
    struct fb_fix_screeninfo fixed;
    unsigned char *mapping;
    int x, y, w, h, bytes;
};

static bool open_screen(struct screen *screen)
{
    int fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    if (fd < 0) { perror("/dev/fb0"); return false; }
    if (ioctl(fd, FBIOGET_VSCREENINFO, &screen->var) < 0 ||
        ioctl(fd, FBIOGET_FSCREENINFO, &screen->fixed) < 0) {
        perror("framebuffer information");
        close(fd);
        return false;
    }

    const struct fb_var_screeninfo *var = &screen->var;
    if (screen->fixed.type != FB_TYPE_PACKED_PIXELS || screen->fixed.visual != FB_VISUAL_TRUECOLOR ||
        (var->bits_per_pixel != 16 && var->bits_per_pixel != 24 && var->bits_per_pixel != 32) ||
        !var->xres || !var->yres || !screen->fixed.smem_len) {
        fprintf(stderr, "Unsupported framebuffer format\n");
        close(fd);
        return false;
    }

    screen->bytes = var->bits_per_pixel / 8;
    const size_t end_x = ((size_t)var->xoffset + var->xres) * screen->bytes;
    const size_t end_y = ((size_t)var->yoffset + var->yres - 1) * screen->fixed.line_length;
    if (end_x > screen->fixed.line_length || end_y + end_x > screen->fixed.smem_len) {
        fprintf(stderr, "Invalid framebuffer geometry\n");
        close(fd);
        return false;
    }
    screen->mapping = mmap(NULL, screen->fixed.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (screen->mapping == MAP_FAILED) { perror("framebuffer mmap"); return false; }

    screen->w = var->xres;
    screen->h = (uint64_t)screen->w * DESKTOP_HEIGHT / DESKTOP_WIDTH;
    if (screen->h > (int)var->yres) {
        screen->h = var->yres;
        screen->w = (uint64_t)screen->h * DESKTOP_WIDTH / DESKTOP_HEIGHT;
    }
    screen->x = (var->xres - screen->w) / 2;
    screen->y = (var->yres - screen->h) / 2;
    if (screen->w > 0 && screen->h > 0) return true;
    munmap(screen->mapping, screen->fixed.smem_len);
    fputs("Invalid desktop viewport\n", stderr);
    return false;
}

static uint32_t channel(uint32_t value, struct fb_bitfield field)
{
    if (!field.length || field.length > 16 || field.offset + field.length > 32) return 0;
    return (value * ((1U << field.length) - 1) / 255) << field.offset;
}

static void present(const struct screen *screen, const uint32_t *pixels)
{
    const struct fb_var_screeninfo *var = &screen->var;
    bool direct = screen->bytes == 4 && var->red.offset == 16 && var->red.length == 8 &&
                  var->green.offset == 8 && var->green.length == 8 &&
                  var->blue.offset == 0 && var->blue.length == 8 && !var->transp.length;
    if (direct && screen->w == (int)var->xres && screen->h == (int)var->yres) {
        size_t line_bytes = (size_t)screen->w * sizeof *pixels;
        for (int y = 0; y < screen->h; y++) {
            unsigned char *row = screen->mapping + (size_t)(y + var->yoffset) * screen->fixed.line_length;
            memcpy(row + (size_t)var->xoffset * sizeof *pixels, pixels + (size_t)y * screen->w, line_bytes);
        }
        return;
    }
    for (int y = 0; y < (int)var->yres; y++) {
        unsigned char *row = screen->mapping + (size_t)(y + var->yoffset) * screen->fixed.line_length;
        for (int x = 0; x < (int)var->xres; x++) {
            uint32_t rgb = 0x111827;
            if (x >= screen->x && x < screen->x + screen->w &&
                y >= screen->y && y < screen->y + screen->h)
                rgb = pixels[(size_t)(y - screen->y) * screen->w + x - screen->x];
            uint32_t color = channel((rgb >> 16) & 255, var->red)
                           | channel((rgb >> 8) & 255, var->green)
                           | channel(rgb & 255, var->blue)
                           | channel(255, var->transp);
            unsigned char *dest = row + (size_t)(x + var->xoffset) * screen->bytes;
            memcpy(dest, &color, screen->bytes);
        }
    }
}

enum {
    MAX_INPUTS = 32, EVENTS_PER_DEVICE = 64, FRAME_INTERVAL_MS = 16, REFRESH_INTERVAL_MS = 1000,
    SHIFT_LEFT = 1 << 0, SHIFT_RIGHT = 1 << 1,
    ALT_LEFT = 1 << 2, ALT_RIGHT = 1 << 3, CTRL_LEFT = 1 << 4, CTRL_RIGHT = 1 << 5,
    SHIFT_MASK = SHIFT_LEFT | SHIFT_RIGHT, ALT_MASK = ALT_LEFT | ALT_RIGHT,
    CTRL_MASK = CTRL_LEFT | CTRL_RIGHT
};
struct input {
    struct input_absinfo abs_x, abs_y;
    unsigned modifiers;
    bool left, suppress_left, dropped;
};

static int open_inputs(struct pollfd *polls, struct input *inputs)
{
    DIR *dir = opendir("/dev/input");
    if (!dir) return 0;
    struct dirent *entry;
    int count = 0;
    while (count < MAX_INPUTS && (entry = readdir(dir))) {
        if (strncmp(entry->d_name, "event", 5) != 0 || !isdigit((unsigned char)entry->d_name[5])) continue;
        char path[sizeof entry->d_name + sizeof "/dev/input/"];
        snprintf(path, sizeof path, "/dev/input/%s", entry->d_name);
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        polls[count] = (struct pollfd){.fd = fd, .events = POLLIN};
        inputs[count] = (struct input){0};
        /* Linux ioctl request codes are 32 bits, and musl takes a signed int. */
        ioctl(fd, (int)EVIOCGABS(ABS_X), &inputs[count].abs_x);
        ioctl(fd, (int)EVIOCGABS(ABS_Y), &inputs[count].abs_y);
        count++;
    }
    closedir(dir);
    return count;
}

struct controls {
    int x, y;
    unsigned modifiers;
    bool left, moved;
};

static int bound(int64_t value, int maximum)
{
    if (value < 0) return 0;
    return value < maximum ? (int)value : maximum - 1;
}

static int absolute_position(const struct input_absinfo *axis, int value, int size)
{
    int64_t span = (int64_t)axis->maximum - axis->minimum;
    if (span <= 0) return 0;
    int64_t offset = (int64_t)value - axis->minimum;
    if (offset <= 0) return 0;
    if (offset >= span) return size - 1;
    return (int)(offset * (size - 1) / span);
}

static int project_axis(int point, int origin, int length, int desktop_length)
{
    int offset = point - origin;
    if (offset < 0) return -1;
    if (offset >= length) return desktop_length;
    return (int)((int64_t)offset * desktop_length / length);
}

static void send_pointer(Desktop *desktop, const struct screen *screen, struct controls *controls)
{
    int x = project_axis(controls->x, screen->x, screen->w, DESKTOP_WIDTH);
    int y = project_axis(controls->y, screen->y, screen->h, DESKTOP_HEIGHT);
    desktop_pointer(desktop, x, y, controls->left);
    controls->moved = false;
}

static unsigned modifier_key(unsigned code)
{
    switch (code) {
    case KEY_LEFTSHIFT: return SHIFT_LEFT;
    case KEY_RIGHTSHIFT: return SHIFT_RIGHT;
    case KEY_LEFTALT: return ALT_LEFT;
    case KEY_RIGHTALT: return ALT_RIGHT;
    case KEY_LEFTCTRL: return CTRL_LEFT;
    case KEY_RIGHTCTRL: return CTRL_RIGHT;
    default: return 0;
    }
}

static bool button_down(const unsigned char *state, unsigned code)
{
    return (state[code / 8] & (1U << (code % 8))) != 0;
}

static void sync_keys(struct input *input, int fd)
{
    unsigned char state[KEY_MAX / 8 + 1] = {0};
    (void)ioctl(fd, (int)EVIOCGKEY(sizeof state), state);
    input->modifiers = 0;
    static const unsigned modifier_codes[] = {
        KEY_LEFTSHIFT, KEY_RIGHTSHIFT, KEY_LEFTALT, KEY_RIGHTALT, KEY_LEFTCTRL, KEY_RIGHTCTRL
    };
    for (size_t i = 0; i < sizeof modifier_codes / sizeof modifier_codes[0]; i++) {
        unsigned code = modifier_codes[i];
        if (button_down(state, code)) input->modifiers |= modifier_key(code);
    }

    bool down = button_down(state, BTN_LEFT);
    /* A newly observed held button cannot begin a click or drag. */
    if (!down) input->suppress_left = false;
    else if (!input->left) input->suppress_left = true;
    input->left = down && !input->suppress_left;
}

static bool combine_controls(struct controls *controls, const struct input *inputs, int count)
{
    bool previously_left = controls->left;
    controls->modifiers = 0;
    controls->left = false;
    for (int i = 0; i < count; i++) {
        controls->modifiers |= inputs[i].modifiers;
        controls->left |= inputs[i].left;
    }
    return controls->left != previously_left;
}

static bool sync_pointer(struct input *input, int fd, const struct screen *screen,
                         struct controls *controls)
{
    bool moved = false;
    if (ioctl(fd, (int)EVIOCGABS(ABS_X), &input->abs_x) == 0 &&
        input->abs_x.maximum > input->abs_x.minimum) {
        controls->x = absolute_position(&input->abs_x, input->abs_x.value, screen->var.xres);
        moved = true;
    }
    if (ioctl(fd, (int)EVIOCGABS(ABS_Y), &input->abs_y) == 0 &&
        input->abs_y.maximum > input->abs_y.minimum) {
        controls->y = absolute_position(&input->abs_y, input->abs_y.value, screen->var.yres);
        moved = true;
    }
    return moved;
}

static bool process_input(Desktop *desktop, const struct screen *screen, struct input *inputs,
                          int count, int index, int fd, const struct input_event *event,
                          struct controls *controls)
{
    struct input *input = &inputs[index];
    if (event->type == EV_SYN && event->code == SYN_DROPPED) {
        input->dropped = true;
        controls->moved = false;
        return false;
    }
    if (input->dropped) {
        if (event->type != EV_SYN || event->code != SYN_REPORT) return false;
        input->dropped = false;
        sync_keys(input, fd);
        bool moved = sync_pointer(input, fd, screen, controls);
        if (!combine_controls(controls, inputs, count) && !moved) return false;
        send_pointer(desktop, screen, controls);
        return true;
    }

    if (event->type == EV_KEY) {
        if (event->code == BTN_LEFT) {
            if (event->value == 0) input->suppress_left = false;
            input->left = event->value != 0 && !input->suppress_left;
            if (!combine_controls(controls, inputs, count) && !controls->moved) return false;
            send_pointer(desktop, screen, controls);
            return true;
        }
        unsigned modifier = modifier_key(event->code);
        if (modifier) {
            if (event->value) input->modifiers |= modifier;
            else input->modifiers &= ~modifier;
            combine_controls(controls, inputs, count);
        } else if (event->value == 1 || (event->value == 2 && !(controls->modifiers & ALT_MASK))) {
            desktop_key(desktop, event->code, controls->modifiers & SHIFT_MASK,
                        controls->modifiers & ALT_MASK, controls->modifiers & CTRL_MASK);
            return true;
        }
    } else if (event->type == EV_REL && event->code == REL_X) {
        controls->x = bound((int64_t)controls->x + event->value, screen->var.xres);
        controls->moved = true;
    } else if (event->type == EV_REL && event->code == REL_Y) {
        controls->y = bound((int64_t)controls->y + event->value, screen->var.yres);
        controls->moved = true;
    } else if (event->type == EV_ABS && event->code == ABS_X) {
        controls->x = absolute_position(&input->abs_x, event->value, screen->var.xres);
        controls->moved = true;
    } else if (event->type == EV_ABS && event->code == ABS_Y) {
        controls->y = absolute_position(&input->abs_y, event->value, screen->var.yres);
        controls->moved = true;
    } else if (event->type == EV_SYN && event->code == SYN_REPORT && controls->moved) {
        send_pointer(desktop, screen, controls);
        return true;
    }
    return false;
}

static int64_t monotonic_ms(void)
{
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) < 0) return 0;
    return (int64_t)time.tv_sec * 1000 + time.tv_nsec / 1000000;
}

static bool power_command(enum DesktopPower action)
{
    const char *path = action == DESKTOP_POWER_RESTART ? "/sbin/reboot" : "/sbin/poweroff";
    pid_t child = fork();
    if (child == 0) {
        execl(path, path, (char *)NULL);
        _exit(127);
    }
    if (child < 0) return false;
    int status;
    pid_t result;
    do {
        result = waitpid(child, &status, 0);
    } while (result < 0 && errno == EINTR);
    return result == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

int main(void)
{
    struct screen screen = {0};
    if (!open_screen(&screen)) return 1;
    uint32_t *pixels = calloc((size_t)screen.w * screen.h, sizeof *pixels);
    if (!pixels || !desktop_renderer_open(screen.w, screen.h)) {
        fputs("Could not initialize Orbit renderer\n", stderr);
        free(pixels);
        munmap(screen.mapping, screen.fixed.smem_len);
        return 1;
    }
    fprintf(stderr, "Orbit rendering at %dx%d\n", screen.w, screen.h);
    Desktop desktop;
    desktop_init(&desktop);
    struct pollfd polls[MAX_INPUTS + 1];
    struct input inputs[MAX_INPUTS];
    int count = open_inputs(polls, inputs);
    struct controls controls = {.x = screen.var.xres / 2, .y = screen.var.yres / 2};

    for (int i = 0; i < count; i++) sync_keys(&inputs[i], polls[i].fd);
    combine_controls(&controls, inputs, count);
    bool dirty = true;
    int64_t frame_due = 0;
    int64_t refresh_due = 0;
    for (;;) {
        int64_t now = monotonic_ms();
        if ((dirty && now >= frame_due) || now >= refresh_due) {
            desktop_render(&desktop, pixels);
            present(&screen, pixels);
            now = monotonic_ms();
            frame_due = now + FRAME_INTERVAL_MS;
            refresh_due = now + REFRESH_INTERVAL_MS;
            dirty = false;
        }

        int timeout = (int)((dirty ? frame_due : refresh_due) - now);
        int close_timeout = terminal_timeout();
        if (close_timeout >= 0 && close_timeout < timeout) timeout = close_timeout;
        polls[count] = (struct pollfd){.fd = terminal_fd(), .events = terminal_events()};
        int ready = poll(polls, count + 1, timeout);
        if (ready < 0) {
            if (errno == EINTR) continue;
            perror("input poll");
            break;
        }

        bool rescan = count == 0;
        for (int i = 0; i < count; i++) {
            if (polls[i].revents & (POLLERR | POLLHUP | POLLNVAL)) rescan = true;
            if (!(polls[i].revents & POLLIN)) continue;
            struct input_event events[EVENTS_PER_DEVICE];
            ssize_t received = read(polls[i].fd, events, sizeof events);
            for (size_t j = 0; received > 0 && j < (size_t)received / sizeof events[0]; j++)
                dirty |= process_input(&desktop, &screen, inputs, count, i, polls[i].fd,
                                       &events[j], &controls);
        }
        if (rescan) {
            for (int i = 0; i < count; i++) close(polls[i].fd);
            count = open_inputs(polls, inputs);
            for (int i = 0; i < count; i++) sync_keys(&inputs[i], polls[i].fd);
            if (combine_controls(&controls, inputs, count)) {
                send_pointer(&desktop, &screen, &controls);
                dirty = true;
            }
        }

        dirty |= terminal_update();
        enum DesktopPower action = desktop_take_power(&desktop);
        if (action != DESKTOP_POWER_NONE && !power_command(action)) {
            desktop_power_failed(&desktop);
            dirty = true;
        }
    }
    terminal_close();
    /* Normal UI exit completes the same bounded teardown as a window close. */
    for (int step = 0; step < 4 && terminal_timeout() >= 0; step++) {
        poll(NULL, 0, terminal_timeout());
        terminal_update();
    }
    for (int i = 0; i < count; i++) close(polls[i].fd);
    desktop_renderer_close();
    free(pixels);
    munmap(screen.mapping, screen.fixed.smem_len);
    return 1;
}
#endif
