#define _POSIX_C_SOURCE 200809L
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __linux__
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

enum { WIDTH = 640, HEIGHT = 480 };
enum { HOME, INFO, CONFIRM, FAILED };
enum { UP, DOWN, NEXT, BACK, ACTIVATE };
enum { INFO_ACTION, RESTART_ACTION, SHUTDOWN_ACTION };

struct rect { int x, y, w, h; };
struct ui {
    int page, focus, action;
    int pointer_x, pointer_y;
    bool pointer_visible, pointer_inside;
};

static uint32_t pixels[HEIGHT][WIDTH];
static const struct rect cards[] = {{70, 171, 500, 58}, {70, 241, 500, 58}, {70, 311, 500, 58}};
static const struct rect info_buttons[] = {{70, 332, 152, 45}};
static const struct rect dialog_buttons[] = {{70, 289, 138, 45}, {222, 289, 176, 45}};
static const char *const names[] = {"System info", "Restart", "Shut down"};
static const char *const descriptions[] = {
    "Build, uptime and memory", "Reboot the virtual machine", "Power off the virtual machine"
};

/* The interface uses a small, original 5-by-7 bitmap alphabet. */
static const uint8_t letters[][7] = {
    {14,17,17,31,17,17,17},{30,17,17,30,17,17,30},{14,17,16,16,16,17,14},
    {30,17,17,17,17,17,30},{31,16,16,30,16,16,31},{31,16,16,30,16,16,16},
    {14,17,16,23,17,17,15},{17,17,17,31,17,17,17},{14,4,4,4,4,4,14},
    {7,2,2,2,2,18,12},{17,18,20,24,20,18,17},{16,16,16,16,16,16,31},
    {17,27,21,21,17,17,17},{17,25,21,19,17,17,17},{14,17,17,17,17,17,14},
    {30,17,17,30,16,16,16},{14,17,17,17,21,18,13},{30,17,17,30,20,18,17},
    {15,16,16,14,1,1,30},{31,4,4,4,4,4,4},{17,17,17,17,17,17,14},
    {17,17,17,17,17,10,4},{17,17,17,21,21,27,17},{17,17,10,4,10,17,17},
    {17,17,10,4,4,4,4},{31,1,2,4,8,16,31}
};
static const uint8_t digits[][7] = {
    {14,17,19,21,25,17,14},{4,12,4,4,4,4,14},{14,17,1,2,4,8,31},
    {30,1,1,14,1,1,30},{2,6,10,18,31,2,2},{31,16,16,30,1,1,30},
    {14,16,16,30,17,17,14},{31,1,2,4,8,8,8},{14,17,17,14,17,17,14},
    {14,17,17,15,1,1,14}
};

static void fill(struct rect r, uint32_t color)
{
    for (int y = r.y < 0 ? 0 : r.y; y < r.y + r.h && y < HEIGHT; y++)
        for (int x = r.x < 0 ? 0 : r.x; x < r.x + r.w && x < WIDTH; x++)
            pixels[y][x] = color;
}

static unsigned int glyph(char c, int row)
{
    if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    if (c >= 'A' && c <= 'Z') return letters[c - 'A'][row];
    if (c >= '0' && c <= '9') return digits[c - '0'][row];
    if (c == '-') return row == 3 ? 14 : 0;
    if (c == '.') return row == 6 ? 4 : 0;
    if (c == ':') return row == 2 || row == 5 ? 4 : 0;
    if (c == '/') return 1U << (row * 4 / 6);
    return 0;
}

static void label(int x, int y, int scale, uint32_t color, const char *value)
{
    for (; *value && x < WIDTH; value++, x += 6 * scale) {
        for (int row = 0; row < 7; row++) {
            unsigned int bits = glyph(*value, row);
            for (int col = 0; col < 5; col++)
                if (bits & (16U >> col))
                    fill((struct rect){x + col * scale, y + row * scale, scale, scale}, color);
        }
    }
}

static bool contains(struct rect r, int x, int y)
{
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static int choices(const struct ui *ui)
{
    if (ui->page == HOME) return 3;
    return ui->page == CONFIRM ? 2 : 1;
}

static void control(struct rect r, bool focus, const char *title, const char *detail)
{
    const uint32_t border = focus ? 0x70e1bf : 0x294150;
    fill(r, border);
    fill((struct rect){r.x + 2, r.y + 2, r.w - 4, r.h - 4}, focus ? 0x244943 : 0x182c3a);
    label(r.x + 17, r.y + (detail ? 10 : 16), 2, 0xf1f7ef, title);
    if (detail) label(r.x + 17, r.y + 36, 1, 0xb6cacf, detail);
}

static void render(const struct ui *ui)
{
    fill((struct rect){0, 0, WIDTH, HEIGHT}, 0x101f2b);
    fill((struct rect){70, 53, 20, 4}, 0x70e1bf);
    fill((struct rect){70, 60, 14, 4}, 0x70e1bf);
    fill((struct rect){70, 67, 8, 4}, 0x70e1bf);
    label(102, 54, 2, 0x70e1bf, "Orbit");
    fill((struct rect){70, 85, 500, 1}, 0x294150);

    if (ui->page == HOME) {
        label(70, 114, 4, 0xf1f7ef, "Home");
        for (int i = 0; i < 3; i++)
            control(cards[i], ui->focus == i, names[i], descriptions[i]);
    } else if (ui->page == INFO) {
        char uptime[40] = "Unavailable";
        char memory[40] = "Unavailable";
        double seconds;
        unsigned long available_kib;
        FILE *file = fopen("/proc/uptime", "r");
        if (file) {
            if (fscanf(file, "%lf", &seconds) == 1)
                snprintf(uptime, sizeof uptime, "%lu seconds", (unsigned long)seconds);
            fclose(file);
        }
        file = fopen("/proc/meminfo", "r");
        if (file) {
            char line[128];
            while (fgets(line, sizeof line, file)) {
                if (sscanf(line, "MemAvailable: %lu", &available_kib) == 1) {
                    snprintf(memory, sizeof memory, "%lu MiB", available_kib / 1024);
                    break;
                }
            }
            fclose(file);
        }
        label(70, 114, 4, 0xf1f7ef, "System info");
        fill((struct rect){70, 171, 500, 142}, 0x182c3a);
        label(89, 192, 2, 0xb6cacf, "Build");
        label(302, 192, 2, 0xf1f7ef, "0.1.0");
        label(89, 229, 2, 0xb6cacf, "Uptime");
        label(302, 229, 2, 0xf1f7ef, uptime);
        label(89, 266, 2, 0xb6cacf, "Memory free");
        label(302, 266, 2, 0xf1f7ef, memory);
        control(info_buttons[0], true, "Back", NULL);
    } else {
        label(70, 114, 4, 0xf1f7ef, ui->page == FAILED ? "Action failed" : names[ui->action]);
        fill((struct rect){70, 171, 500, 94}, 0x182c3a);
        label(89, 197, 2, 0xf1f7ef, ui->page == FAILED ? "Power command failed." : descriptions[ui->action]);
        if (ui->page == CONFIRM) {
            control(dialog_buttons[0], ui->focus == 0, "Cancel", NULL);
            control(dialog_buttons[1], ui->focus == 1, names[ui->action], NULL);
        } else control(dialog_buttons[0], true, "Back", NULL);
    }

    fill((struct rect){70, 402, 500, 1}, 0x294150);
    label(70, 423, 1, 0xb6cacf, "ARROWS / TAB TO MOVE      ENTER TO SELECT      ESC TO GO BACK");
    if (ui->pointer_visible && ui->pointer_inside) {
        for (int row = 0; row < 12; row++) {
            int width = row < 9 ? 1 + row / 2 : 3;
            fill((struct rect){ui->pointer_x, ui->pointer_y + row, width + 2, 1}, 0x101f2b);
            fill((struct rect){ui->pointer_x + 1, ui->pointer_y + row, width, 1}, 0xf1f7ef);
        }
    }
}

#ifdef __linux__
static bool power_command(int action)
{
    const char *path = action == RESTART_ACTION ? "/sbin/reboot" : "/sbin/poweroff";
    pid_t child = fork();
    if (child == 0) {
        execl(path, path, (char *)NULL);
        _exit(127);
    }
    int status;
    return child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
#else
static bool power_command(int action) { (void)action; return false; }
#endif

static void dispatch(struct ui *ui, int event)
{
    if (event == BACK) {
        if (ui->page != HOME) {
            ui->page = HOME;
            ui->focus = ui->action;
        }
    } else if (event == ACTIVATE) {
        if (ui->page == HOME) {
            ui->action = ui->focus;
            ui->page = ui->action == INFO_ACTION ? INFO : CONFIRM;
            ui->focus = 0;
        } else if (ui->page == CONFIRM && ui->focus == 1) {
            if (!power_command(ui->action)) {
                ui->page = FAILED;
                ui->focus = 0;
            }
        } else dispatch(ui, BACK);
    } else {
        int count = choices(ui);
        ui->focus = (ui->focus + count + (event == UP ? -1 : 1)) % count;
    }
}

static void click(struct ui *ui)
{
    if (!ui->pointer_inside) return;
    const struct rect *buttons = ui->page == HOME ? cards : info_buttons;
    if (ui->page == CONFIRM || ui->page == FAILED) buttons = dialog_buttons;

    for (int i = 0; i < choices(ui); i++) {
        if (contains(buttons[i], ui->pointer_x, ui->pointer_y)) {
            ui->focus = i;
            dispatch(ui, ACTIVATE);
            return;
        }
    }
}

#ifndef __linux__
/* Host preview and a smoke test for navigation without Linux device headers. */
int main(void)
{
    struct ui ui = {0};
    dispatch(&ui, DOWN);
    dispatch(&ui, ACTIVATE);
    if (ui.page != CONFIRM || ui.action != RESTART_ACTION || ui.focus != 0) return 1;
    dispatch(&ui, ACTIVATE);
    if (ui.page != HOME || ui.focus != RESTART_ACTION) return 1;
    ui.pointer_x = 90;
    ui.pointer_y = 190;
    ui.pointer_inside = true;
    click(&ui);
    if (ui.page != INFO) return 1;
    dispatch(&ui, BACK);
    render(&ui);
    printf("P6\n%d %d\n255\n", WIDTH, HEIGHT);
    for (int y = 0; y < HEIGHT; y++)
        for (int x = 0; x < WIDTH; x++) {
            uint32_t rgb = pixels[y][x];
            const unsigned char bytes[] = {rgb >> 16, rgb >> 8, rgb};
            if (fwrite(bytes, sizeof bytes, 1, stdout) != 1) return 1;
        }
    return fflush(stdout) != 0;
}
#else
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
    screen->h = (uint64_t)screen->w * HEIGHT / WIDTH;
    if (screen->h > (int)var->yres) {
        screen->h = var->yres;
        screen->w = (uint64_t)screen->h * WIDTH / HEIGHT;
    }
    screen->x = (var->xres - screen->w) / 2;
    screen->y = (var->yres - screen->h) / 2;
    return screen->w > 0 && screen->h > 0;
}

static uint32_t channel(uint32_t value, struct fb_bitfield field)
{
    if (!field.length || field.length > 16 || field.offset + field.length > 32) return 0;
    return (value * ((1U << field.length) - 1) / 255) << field.offset;
}

static void present(const struct screen *screen)
{
    const struct fb_var_screeninfo *var = &screen->var;
    for (int y = 0; y < (int)var->yres; y++) {
        unsigned char *row = screen->mapping + (size_t)(y + var->yoffset) * screen->fixed.line_length;
        for (int x = 0; x < (int)var->xres; x++) {
            uint32_t rgb = 0x101f2b;
            if (x >= screen->x && x < screen->x + screen->w &&
                y >= screen->y && y < screen->y + screen->h)
                rgb = pixels[(y - screen->y) * HEIGHT / screen->h][(x - screen->x) * WIDTH / screen->w];
            uint32_t color = channel((rgb >> 16) & 255, var->red)
                           | channel((rgb >> 8) & 255, var->green)
                           | channel(rgb & 255, var->blue)
                           | channel(255, var->transp);
            unsigned char *dest = row + (size_t)(x + var->xoffset) * screen->bytes;
            memcpy(dest, &color, screen->bytes);
        }
    }
}

enum { MAX_INPUTS = 32 };
struct input { struct input_absinfo abs_x, abs_y; };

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
        ioctl(fd, EVIOCGABS(ABS_X), &inputs[count].abs_x);
        ioctl(fd, EVIOCGABS(ABS_Y), &inputs[count].abs_y);
        count++;
    }
    closedir(dir);
    return count;
}

static int key_action(unsigned short key)
{
    switch (key) {
    case KEY_UP: case KEY_LEFT: return UP;
    case KEY_DOWN: case KEY_RIGHT: return DOWN;
    case KEY_TAB: return NEXT;
    case KEY_ESC: case KEY_BACKSPACE: return BACK;
    case KEY_ENTER: case KEY_KPENTER: case KEY_SPACE: return ACTIVATE;
    default: return -1;
    }
}

static int bound(int value, int maximum)
{
    if (value < 0) return 0;
    return value < maximum ? value : maximum - 1;
}

static int absolute_position(const struct input_absinfo *axis, int value, int size)
{
    int64_t span = (int64_t)axis->maximum - axis->minimum;
    if (span <= 0) return 0;
    return (int)(((int64_t)value - axis->minimum) * (size - 1) / span);
}

static void process_input(struct ui *ui, const struct screen *screen, const struct input *input,
                          const struct input_event *event, int *px, int *py)
{
    if (event->type == EV_KEY && event->code != BTN_LEFT) {
        int action = key_action(event->code);
        if (action >= 0 && (event->value == 1 || (event->value == 2 && (action == UP || action == DOWN))))
            dispatch(ui, action);
        return;
    }

    if (event->type == EV_REL && event->code == REL_X) *px += event->value;
    else if (event->type == EV_REL && event->code == REL_Y) *py += event->value;
    else if (event->type == EV_ABS && event->code == ABS_X)
        *px = absolute_position(&input->abs_x, event->value, screen->var.xres);
    else if (event->type == EV_ABS && event->code == ABS_Y)
        *py = absolute_position(&input->abs_y, event->value, screen->var.yres);
    else if (event->type != EV_KEY || event->code != BTN_LEFT || event->value != 1) return;

    *px = bound(*px, screen->var.xres);
    *py = bound(*py, screen->var.yres);
    ui->pointer_visible = true;
    ui->pointer_inside = contains((struct rect){screen->x, screen->y, screen->w, screen->h}, *px, *py);
    ui->pointer_x = (*px - screen->x) * WIDTH / screen->w;
    ui->pointer_y = (*py - screen->y) * HEIGHT / screen->h;
    if (event->type == EV_KEY) click(ui);
}

int main(void)
{
    struct screen screen = {0};
    if (!open_screen(&screen)) return 1;
    struct ui ui = {0};
    struct pollfd polls[MAX_INPUTS];
    struct input inputs[MAX_INPUTS];
    int count = open_inputs(polls, inputs);
    int px = screen.var.xres / 2, py = screen.var.yres / 2;
    for (;;) {
        render(&ui);
        present(&screen);
        if (poll(polls, count, 1000) < 0) break;
        bool rescan = count == 0;
        for (int i = 0; i < count; i++) {
            if (polls[i].revents & (POLLERR | POLLHUP | POLLNVAL)) rescan = true;
            if (!(polls[i].revents & POLLIN)) continue;
            struct input_event event;
            while (read(polls[i].fd, &event, sizeof event) == (ssize_t)sizeof event)
                process_input(&ui, &screen, &inputs[i], &event, &px, &py);
        }
        if (rescan) {
            for (int i = 0; i < count; i++) close(polls[i].fd);
            count = open_inputs(polls, inputs);
        }
    }
    perror("input poll");
    for (int i = 0; i < count; i++) close(polls[i].fd);
    munmap(screen.mapping, screen.fixed.smem_len);
    return 1;
}
#endif
