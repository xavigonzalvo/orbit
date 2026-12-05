#define _POSIX_C_SOURCE 200809L
#include "desktop.h"
#include "apps.h"
#include "terminal.h"
#include "font.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { BAR_Y = 540, TITLE_H = 40, MIN_W = 360, MIN_H = 230 };
enum { MENU_NONE, MENU_APPS, MENU_POWER };
enum { GRAB_NONE, GRAB_MOVE, GRAB_RESIZE };
enum { ICON_LAUNCHER = APP_COUNT, ICON_POWER };
enum {
    KEY_ESC = 1, KEY_1 = 2, KEY_4 = 5, KEY_TAB = 15, KEY_ENTER = 28, KEY_SPACE = 57,
    KEY_F4 = 62, KEY_F10 = 68, KEY_UP = 103, KEY_LEFT = 105,
    KEY_RIGHT = 106, KEY_DOWN = 108, KEY_LEFTMETA = 125, KEY_RIGHTMETA = 126
};

static const DesktopRect screen = {0, 0, DESKTOP_WIDTH, DESKTOP_HEIGHT};
static const DesktopRect defaults[APP_COUNT] = {
    [APP_FILES] = {104, 104, 576, 360},
    [APP_NOTES] = {344, 152, 474, 320},
    [APP_SYSTEM] = {270, 138, 450, 316},
    [APP_TERMINAL] = {262, 176, 580, 340}
};
static const char *const titles[APP_COUNT] = {"Files", "Notes", "System", "Terminal"};
static const uint32_t icon_colors[APP_COUNT] = {0x6775e8, 0xd17b35, 0x248f84, 0x455770};
static const DesktopRect bar = {12, BAR_Y, 936, 48};
static const DesktopRect launcher = {21, 548, 103, 32};
static const DesktopRect power = {893, 548, 38, 32};
static const DesktopRect apps_menu = {12, 313, 292, 218};
static const DesktopRect power_menu = {748, 396, 200, 135};
static const DesktopRect modal = {282, 220, 396, 160};
static const DesktopRect cancel = {454, 328, 88, 34};
static const DesktopRect accept = {552, 328, 106, 34};
static const uint32_t paper = 0xf6f8fc, ink = 0x17243a, muted = 0x52627a;
static const uint32_t pale = 0xdce7fa, bar_ink = 0xe6edf9, mint = 0x9af0dc;

static uint32_t *surface, *wallpaper;
static int surface_width, surface_height;
static DesktopRect clip;

static int pixel_x(int x) { return (int)((int64_t)x * surface_width / DESKTOP_WIDTH); }
static int pixel_y(int y) { return (int)((int64_t)y * surface_height / DESKTOP_HEIGHT); }

static int min(int a, int b) { return a < b ? a : b; }
static int max(int a, int b) { return a > b ? a : b; }
static int clamp(int n, int low, int high) { return min(max(n, low), high); }

static bool contains(DesktopRect r, int x, int y)
{
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

static DesktopRect inset(DesktopRect r, int amount)
{
    return (DesktopRect){r.x + amount, r.y + amount, r.w - amount * 2, r.h - amount * 2};
}

static void fill_pixels(DesktopRect rect, uint32_t color)
{
    int x0 = max(rect.x, pixel_x(clip.x)), x1 = min(rect.x + rect.w, pixel_x(clip.x + clip.w));
    int y0 = max(rect.y, pixel_y(clip.y)), y1 = min(rect.y + rect.h, pixel_y(clip.y + clip.h));
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) surface[(size_t)y * surface_width + x] = color;
}

static DesktopRect physical_rect(DesktopRect rect)
{
    int x = pixel_x(rect.x), y = pixel_y(rect.y);
    return (DesktopRect){x, y, pixel_x(rect.x + rect.w) - x, pixel_y(rect.y + rect.h) - y};
}

void desktop_rect(DesktopRect rect, uint32_t color)
{
    fill_pixels(physical_rect(rect), color);
}

void desktop_round(DesktopRect rect, int radius, uint32_t color)
{
    DesktopRect r = physical_rect(rect);
    radius = min(pixel_y(radius), min(r.w, r.h) / 2);
    int span = 0;
    for (int offset = 0; offset < radius; offset++) {
        int bend = radius - offset - 1;
        while ((span + 1) * (span + 1) + bend * bend <= radius * radius) span++;
        int edge = radius - span;
        fill_pixels((DesktopRect){r.x + edge, r.y + offset, r.w - 2 * edge, 1}, color);
        fill_pixels((DesktopRect){r.x + edge, r.y + r.h - 1 - offset, r.w - 2 * edge, 1}, color);
    }
    fill_pixels((DesktopRect){r.x, r.y + radius, r.w, r.h - 2 * radius}, color);
}

int desktop_text_width(const char *text, int scale)
{
    size_t count = strlen(text);
    return count ? ((int)count * 6 - 1) * scale : 0;
}

static uint32_t blend(uint32_t below, uint32_t above, unsigned alpha)
{
    unsigned inverse = 255 - alpha;
    unsigned red = (((below >> 16) & 255) * inverse + ((above >> 16) & 255) * alpha + 127) / 255;
    unsigned green = (((below >> 8) & 255) * inverse + ((above >> 8) & 255) * alpha + 127) / 255;
    unsigned blue = ((below & 255) * inverse + (above & 255) * alpha + 127) / 255;
    return red << 16 | green << 8 | blue;
}

void desktop_text(int x, int y, int scale, uint32_t color, const char *text)
{
    DesktopRect bounds = physical_rect(clip);
    int baseline = pixel_y(y + 8 * scale);
    int size = max(1, pixel_y(10 * scale));
    for (; *text && x < clip.x + clip.w; text++, x += scale * 6) {
        const OrbitGlyph *glyph = orbit_font_glyph((unsigned char)*text, scale, size);
        if (!glyph || !glyph->coverage) continue;
        int left = pixel_x(x) + glyph->left;
        int top = baseline - glyph->top;
        for (int row = max(0, bounds.y - top); row < min(glyph->height, bounds.y + bounds.h - top); row++) {
            for (int col = max(0, bounds.x - left); col < min(glyph->width, bounds.x + bounds.w - left); col++) {
                unsigned alpha = glyph->coverage[(size_t)row * glyph->width + col];
                uint32_t *pixel = &surface[(size_t)(top + row) * surface_width + left + col];
                if (alpha) *pixel = alpha == 255 ? color : blend(*pixel, color, alpha);
            }
        }
    }
}

static void centered(DesktopRect r, int scale, uint32_t color, const char *text)
{
    int width = desktop_text_width(text, scale);
    desktop_text(r.x + (r.w - width) / 2, r.y + (r.h - scale * 7) / 2, scale, color, text);
}

static uint32_t mix(uint32_t from, uint32_t to, int percent)
{
    percent = clamp(percent, 0, 100);
    unsigned r = ((from >> 16) * (100 - percent) + (to >> 16) * percent) / 100;
    unsigned g = (((from >> 8) & 255) * (100 - percent) + ((to >> 8) & 255) * percent) / 100;
    unsigned b = ((from & 255) * (100 - percent) + (to & 255) * percent) / 100;
    return r << 16 | g << 8 | b;
}

static void wallpaper_init(void)
{
    if (!wallpaper) return;
    for (int y = 0; y < surface_height; y++) {
        for (int x = 0; x < surface_width; x++) {
            double logical_x = (double)x * DESKTOP_WIDTH / surface_width;
            double logical_y = (double)y * DESKTOP_HEIGHT / surface_height;
            double dx = logical_x - 760, dy = logical_y - 232;
            double qx = (3 * dx - 2 * dy) / 4;
            double qy = (2 * dx + 3 * dy) / 3;
            int orbit = (4 * qx * qx + 15 * qy * qy) / 256;
            int glow = max(0, 75 - (dx * dx + dy * dy) / 2700);
            uint32_t base = mix(0x111728, 0x3c3371, glow);
            base = mix(base, 0x164b64, max(0, (logical_y - logical_x / 3) / 7));
            int trails = 0;
            const int paths[] = {300, 460, 690, 990, 1360, 1800};
            for (size_t i = 0; i < sizeof paths / sizeof paths[0]; i++) {
                int dist = orbit - paths[i];
                if (dist < 0) dist = -dist;
                trails = max(trails, (24 - dist) * 2);
            }
            base = mix(base, mix(0x5582ce, 0xb981c8, (logical_x - 570) / 5), trails);
            if (((int)logical_x + 7) % 37 == 0 && ((int)logical_y + 11) % 37 == 0)
                base = mix(base, 0x9eacd9, 18);
            wallpaper[(size_t)y * surface_width + x] = base;
        }
    }
}

static void icon(int type, int x, int y, int size, uint32_t background)
{
    DesktopRect tile = {x, y, size, size};
    if (type < APP_COUNT)
        desktop_round(tile, size / 4, background);
    uint32_t fg = type == ICON_POWER || type == ICON_LAUNCHER ? background : 0xffffff;
    int cx = x + size / 2;
    int cy = y + size / 2;
    switch (type) {
    case APP_FILES:
        desktop_round((DesktopRect){cx - 7, cy - 5, 8, 4}, 1, fg);
        desktop_round((DesktopRect){cx - 7, cy - 3, 15, 9}, 2, fg);
        break;
    case APP_NOTES:
        desktop_round((DesktopRect){cx - 6, cy - 7, 12, 14}, 2, fg);
        desktop_rect((DesktopRect){cx - 3, cy - 3, 6, 1}, background);
        desktop_rect((DesktopRect){cx - 3, cy, 6, 1}, background);
        desktop_rect((DesktopRect){cx - 3, cy + 3, 4, 1}, background);
        break;
    case APP_SYSTEM:
        desktop_rect((DesktopRect){cx - 7, cy + 2, 3, 5}, fg);
        desktop_rect((DesktopRect){cx - 1, cy - 2, 3, 9}, fg);
        desktop_rect((DesktopRect){cx + 5, cy - 6, 3, 13}, fg);
        break;
    case APP_TERMINAL:
        for (int offset = -3; offset <= 3; offset++) {
            int edge = 3 - (offset < 0 ? -offset : offset);
            desktop_rect((DesktopRect){cx - 6 + edge, cy + offset, 2, 1}, fg);
        }
        desktop_rect((DesktopRect){cx + 1, cy + 3, 6, 1}, fg);
        break;
    case ICON_LAUNCHER:
        for (int row = 0; row < 2; row++)
            for (int col = 0; col < 2; col++)
                desktop_round((DesktopRect){cx - 6 + col * 7, cy - 6 + row * 7, 5, 5}, 1, fg);
        break;
    case ICON_POWER:
        desktop_round((DesktopRect){cx - 6, cy - 6, 12, 12}, 6, fg);
        desktop_round((DesktopRect){cx - 4, cy - 4, 8, 8}, 4, 0x1b2338);
        desktop_rect((DesktopRect){cx - 2, cy - 7, 4, 5}, 0x1b2338);
        desktop_rect((DesktopRect){cx, cy - 8, 1, 7}, fg);
        break;
    }
}

static DesktopRect window_bounds(const DesktopWindow *window)
{
    return window->maximized ? (DesktopRect){12, 12, 936, 519} : window->bounds;
}

static DesktopRect content_bounds(DesktopRect frame)
{
    return (DesktopRect){frame.x + 1, frame.y + TITLE_H, frame.w - 2, frame.h - TITLE_H - 8};
}

static DesktopRect window_control(DesktopRect frame, int index)
{
    return (DesktopRect){frame.x + frame.w - 110 + index * 32, frame.y + 7, 28, 24};
}

static DesktopRect resize_handle(DesktopRect frame)
{
    return (DesktopRect){frame.x + frame.w - 15, frame.y + frame.h - 15, 15, 15};
}

static DesktopRect task_button(DesktopApp app)
{
    return (DesktopRect){135 + app * 111, 548, 102, 32};
}

static DesktopRect app_menu_button(int index)
{
    return (DesktopRect){22, 346 + index * 43, 272, 38};
}

static DesktopRect power_menu_button(int index)
{
    return (DesktopRect){758, 433 + index * 39, 180, 34};
}

static int focused_app(const Desktop *desktop)
{
    for (int i = APP_COUNT - 1; i >= 0; i--) {
        DesktopApp app = desktop->z_order[i];
        if (desktop->windows[app].open && !desktop->windows[app].minimized) return app;
    }
    return -1;
}

static void front(Desktop *desktop, DesktopApp app)
{
    int index = 0;
    while (desktop->z_order[index] != app) index++;
    for (; index < APP_COUNT - 1; index++)
        desktop->z_order[index] = desktop->z_order[index + 1];
    desktop->z_order[APP_COUNT - 1] = app;
}

static void launch(Desktop *desktop, DesktopApp app)
{
    DesktopWindow *window = &desktop->windows[app];
    if (!window->open) {
        window->bounds = defaults[app];
        window->maximized = false;
        if (app == APP_TERMINAL) terminal_open();
    }
    window->open = true;
    window->minimized = false;
    desktop->menu = MENU_NONE;
    front(desktop, app);
}

static void close_window(Desktop *desktop, DesktopApp app)
{
    desktop->windows[app].open = false;
    if (app == APP_TERMINAL) terminal_close();
}

static bool hovering(const Desktop *desktop, DesktopRect r)
{
    return desktop->pointer_visible && contains(r, desktop->pointer_x, desktop->pointer_y);
}

static void draw_window(Desktop *desktop, DesktopApp app, bool active)
{
    const DesktopWindow *window = &desktop->windows[app];
    if (!window->open || window->minimized) return;
    DesktopRect frame = window_bounds(window);
    DesktopRect shadow = {frame.x + 3, frame.y + 5, frame.w + 2, frame.h + 1};
    desktop_round(shadow, 13, 0x141a2c);
    desktop_round(frame, 11, active ? 0xb5d0ed : 0x8795ae);
    desktop_round(inset(frame, 1), 10, paper);
    DesktopRect header = {frame.x + 1, frame.y + 1, frame.w - 2, TITLE_H + 5};
    desktop_round(header, 10, active ? 0xedf1f8 : 0xdce4f0);
    desktop_rect((DesktopRect){frame.x + 1, frame.y + TITLE_H - 1, frame.w - 2, 1}, 0xd4ddef);
    icon(app, frame.x + 9, frame.y + 8, 23, icon_colors[app]);
    desktop_text(frame.x + 40, frame.y + 13, 2, ink, titles[app]);

    DesktopRect content = content_bounds(frame);
    desktop_rect(content, paper);
    clip = content;
    if (app == APP_TERMINAL) terminal_render(content);
    else app_render(app, content);
    clip = screen;

    for (int i = 0; i < 3; i++) {
        DesktopRect control = window_control(frame, i);
        int cx = control.x + control.w / 2;
        int cy = control.y + control.h / 2;
        bool hover = active && hovering(desktop, control);
        if (hover) desktop_round(control, 6, i == 2 ? 0xf8dbe0 : 0xdce5f2);
        if (i == 0) {
            desktop_rect((DesktopRect){cx - 4, cy + 3, 9, 2}, 0x546782);
        } else if (i == 1) {
            desktop_rect((DesktopRect){cx - 4, cy - 4, 9, 9}, 0x546782);
            desktop_rect((DesktopRect){cx - 3, cy - 2, 7, 6}, hover ? 0xdce5f2 : active ? 0xedf1f8 : 0xdce4f0);
            if (window->maximized) desktop_rect((DesktopRect){cx - 2, cy - 6, 9, 1}, 0x546782);
        } else {
            for (int d = -4; d <= 4; d++) {
                desktop_rect((DesktopRect){cx + d, cy + d, 2, 1}, hover ? 0x973650 : 0x546782);
                desktop_rect((DesktopRect){cx + d, cy - d, 2, 1}, hover ? 0x973650 : 0x546782);
            }
        }
    }
    if (!window->maximized) {
        for (int i = 0; i < 3; i++)
            desktop_rect((DesktopRect){frame.x + frame.w - 7 - i * 3, frame.y + frame.h - 5, 2, 2}, 0xa5b4cd);
    }
}

static DesktopRect shortcut(DesktopApp app)
{
    return (DesktopRect){870, 34 + app * 72, 62, 63};
}

static void draw_shortcuts(const Desktop *desktop)
{
    for (DesktopApp app = 0; app < APP_COUNT; app++) {
        DesktopRect target = shortcut(app);
        if (hovering(desktop, target)) desktop_round(target, 9, 0x343558);
        icon(app, target.x + 13, target.y + 5, 36, icon_colors[app]);
        centered((DesktopRect){target.x, target.y + 46, target.w, 14}, 1, bar_ink, titles[app]);
    }
}

static void draw_taskbar(const Desktop *desktop, int active)
{
    desktop_round((DesktopRect){10, BAR_Y + 2, 940, 48}, 15, 0x11172a);
    desktop_round(bar, 14, 0x364061);
    desktop_round(inset(bar, 1), 13, 0x161d31);

    desktop_round(launcher, 8, hovering(desktop, launcher) || desktop->menu == MENU_APPS
                  ? 0xb9faeb : mint);
    icon(ICON_LAUNCHER, launcher.x + 7, launcher.y + 4, 24, 0x163f42);
    desktop_text(launcher.x + 35, launcher.y + 12, 1, 0x163f42, "Launch");
    for (DesktopApp app = 0; app < APP_COUNT; app++) {
        if (!desktop->windows[app].open) continue;
        DesktopRect tab = task_button(app);
        uint32_t bg = (int)app == active ? 0x38466b : 0x232d46;
        if (hovering(desktop, tab)) bg = 0x445478;
        desktop_round(tab, 7, bg);
        icon(app, tab.x + 7, tab.y + 5, 22, icon_colors[app]);
        desktop_text(tab.x + 37, tab.y + 12, 1, bar_ink, titles[app]);
        if ((int)app == active)
            desktop_round((DesktopRect){tab.x + 40, tab.y + tab.h - 3, 20, 2}, 1, mint);
    }
    time_t now = time(NULL);
    struct tm date;
    char clock[20] = "";
    if (localtime_r(&now, &date)) strftime(clock, sizeof clock, "%H:%M", &date);
    desktop_text(850, 560, 1, pale, clock);
    desktop_round(power, 7, 0x1b2338);
    icon(ICON_POWER, power.x + 7, power.y + 4, 24,
         hovering(desktop, power) || desktop->menu == MENU_POWER ? mint : pale);
}

static void draw_menu(const Desktop *desktop)
{
    if (desktop->menu == MENU_NONE) return;
    bool apps = desktop->menu == MENU_APPS;
    DesktopRect menu = apps ? apps_menu : power_menu;
    desktop_round((DesktopRect){menu.x + 3, menu.y + 4, menu.w, menu.h}, 13, 0x14192b);
    desktop_round(menu, 12, 0x536383);
    desktop_round(inset(menu, 1), 11, 0x1b2338);
    desktop_text(menu.x + 12, menu.y + 12, 2, bar_ink, apps ? "Applications" : "Power");
    for (int i = 0; i < (apps ? APP_COUNT : 2); i++) {
        DesktopRect row = apps ? app_menu_button(i) : power_menu_button(i);
        desktop_round(row, 7, desktop->menu_item == i || hovering(desktop, row) ? 0x354465 : 0x242e46);
        if (apps) {
            static const char *const key_hints[] = {"Alt+1", "Alt+2", "Alt+3", "Alt+4"};
            icon(i, row.x + 8, row.y + 6, 25, icon_colors[i]);
            desktop_text(row.x + 44, row.y + 12, 2, bar_ink, titles[i]);
            desktop_text(row.x + 224, row.y + 16, 1, pale, key_hints[i]);
        } else {
            desktop_text(row.x + 12, row.y + 10, 2, bar_ink, i == 0 ? "Restart" : "Shut down");
        }
    }
}

static void draw_dialog(const Desktop *desktop)
{
    if (desktop->dialog == DESKTOP_POWER_NONE && !desktop->power_failed) return;
    for (size_t i = 0; i < (size_t)surface_width * surface_height; i++)
        surface[i] = mix(surface[i], 0x12182a, 64);
    desktop_round(modal, 13, paper);
    bool shutdown = desktop->dialog == DESKTOP_POWER_SHUTDOWN;
    bool failed = desktop->power_failed;
    const char *title = failed ? "Power action failed" : shutdown ? "Shut down Orbit?" : "Restart Orbit?";
    const char *message = failed ? "The guest could not complete the action." :
                          shutdown ? "This will turn off the virtual machine." :
                                     "The virtual machine will start again.";
    desktop_text(304, 243, 2, ink, title);
    desktop_text(304, 280, 1, muted, message);
    desktop_rect((DesktopRect){304, 310, 352, 1}, 0xdce4f2);
    if (!failed) {
        desktop_round(cancel, 7, 0xe4eafa);
        centered(cancel, 1, ink, "Cancel");
        if (!desktop->confirm_focus) desktop_round((DesktopRect){477, 357, 40, 2}, 1, 0x6376a2);
    }
    desktop_round(accept, 7, shutdown ? 0xa13f54 : 0x254771);
    centered(accept, 1, 0xffffff, failed ? "Close" : shutdown ? "Shut down" : "Restart");
    if (desktop->confirm_focus || failed)
        desktop_round((DesktopRect){585, 357, 40, 2}, 1, mint);
}

static void draw_cursor(const Desktop *desktop)
{
    if (!desktop->pointer_visible) return;
    int x = desktop->pointer_x, y = desktop->pointer_y;
    if (desktop->grab_mode == GRAB_RESIZE) {
        for (int i = -5; i <= 5; i++) {
            desktop_rect((DesktopRect){x + i - 1, y + i - 1, 4, 4}, 0x142039);
            desktop_rect((DesktopRect){x + i, y + i, 2, 2}, 0xffffff);
        }
        return;
    }
    for (int row = 0; row < 15; row++) {
        int width = row < 11 ? row + 2 : 5;
        desktop_rect((DesktopRect){x, y + row, width, 1}, 0x17243a);
        if (row > 0 && row != 10)
            desktop_rect((DesktopRect){x + 1, y + row, width - 2, 1}, 0xf9fbff);
    }
}

bool desktop_renderer_open(int width, int height)
{
    if (width <= 0 || height <= 0 || (size_t)width > SIZE_MAX / sizeof *wallpaper / height)
        return false;
    if (!orbit_font_open()) return false;
    surface_width = width;
    surface_height = height;
    wallpaper = malloc((size_t)width * height * sizeof *wallpaper);
    wallpaper_init();
    return true;
}

void desktop_renderer_close(void)
{
    free(wallpaper);
    wallpaper = NULL;
    orbit_font_close();
}

void desktop_render(Desktop *desktop, uint32_t *pixels)
{
    surface = pixels;
    clip = screen;
    if (wallpaper) memcpy(surface, wallpaper, (size_t)surface_width * surface_height * sizeof *surface);
    else desktop_rect(screen, 0x111728);
    draw_shortcuts(desktop);
    int active = focused_app(desktop);
    for (int i = 0; i < APP_COUNT; i++)
        draw_window(desktop, desktop->z_order[i], (int)desktop->z_order[i] == active);
    draw_taskbar(desktop, active);
    draw_menu(desktop);
    draw_dialog(desktop);
    draw_cursor(desktop);
}

void desktop_init(Desktop *desktop)
{
    *desktop = (Desktop){.pointer_x = DESKTOP_WIDTH / 2, .pointer_y = DESKTOP_HEIGHT / 2,
                         .grab_app = -1, .menu_item = -1};
    for (DesktopApp app = 0; app < APP_COUNT; app++) desktop->z_order[app] = app;
    launch(desktop, APP_FILES);
}

static void toggle_menu(Desktop *desktop, int menu)
{
    desktop->menu = desktop->menu == menu ? MENU_NONE : menu;
    desktop->menu_item = -1;
}

static void select_menu_item(Desktop *desktop, int index)
{
    if (desktop->menu == MENU_APPS) {
        launch(desktop, index);
    } else {
        desktop->dialog = index == 0 ? DESKTOP_POWER_RESTART : DESKTOP_POWER_SHUTDOWN;
        desktop->confirm_focus = false;
        desktop->menu = MENU_NONE;
    }
}

static void dismiss_dialog(Desktop *desktop)
{
    desktop->dialog = DESKTOP_POWER_NONE;
    desktop->power_failed = false;
}

static void confirm_dialog(Desktop *desktop)
{
    desktop->pending = desktop->dialog;
    dismiss_dialog(desktop);
}

static void press(Desktop *desktop)
{
    int x = desktop->pointer_x, y = desktop->pointer_y;
    if (desktop->dialog != DESKTOP_POWER_NONE || desktop->power_failed) {
        if (contains(accept, x, y)) confirm_dialog(desktop);
        else if (contains(cancel, x, y) && !desktop->power_failed) dismiss_dialog(desktop);
        return;
    }

    if (contains(launcher, x, y)) {
        toggle_menu(desktop, MENU_APPS);
        return;
    }
    if (contains(power, x, y)) {
        toggle_menu(desktop, MENU_POWER);
        return;
    }
    if (desktop->menu != MENU_NONE) {
        bool apps = desktop->menu == MENU_APPS;
        for (int i = 0; i < (apps ? APP_COUNT : 2); i++) {
            DesktopRect row = apps ? app_menu_button(i) : power_menu_button(i);
            if (contains(row, x, y)) {
                select_menu_item(desktop, i);
                return;
            }
        }
        if (contains(apps ? apps_menu : power_menu, x, y)) return;
        desktop->menu = MENU_NONE;
    }

    if (y >= BAR_Y) {
        int focused = focused_app(desktop);
        for (DesktopApp app = 0; app < APP_COUNT; app++) {
            DesktopWindow *window = &desktop->windows[app];
            if (!window->open || !contains(task_button(app), x, y)) continue;
            if ((int)app == focused) window->minimized = true;
            else launch(desktop, app);
            break;
        }
        return;
    }

    for (int i = APP_COUNT - 1; i >= 0; i--) {
        DesktopApp app = desktop->z_order[i];
        DesktopWindow *window = &desktop->windows[app];
        DesktopRect frame = window_bounds(window);
        if (!window->open || window->minimized || !contains(frame, x, y)) continue;
        front(desktop, app);

        if (contains(window_control(frame, 0), x, y)) window->minimized = true;
        else if (contains(window_control(frame, 1), x, y)) window->maximized = !window->maximized;
        else if (contains(window_control(frame, 2), x, y)) close_window(desktop, app);
        else if (!window->maximized &&
                 (contains(resize_handle(frame), x, y) || y < frame.y + TITLE_H)) {
            desktop->grab_mode = contains(resize_handle(frame), x, y) ? GRAB_RESIZE : GRAB_MOVE;
            desktop->grab_app = app;
            desktop->drag_bounds = frame;
            desktop->drag_x = x;
            desktop->drag_y = y;
        } else {
            DesktopRect content = content_bounds(frame);
            if (app != APP_TERMINAL && contains(content, x, y)) app_click(app, content, x, y);
        }
        return;
    }
    for (DesktopApp app = 0; app < APP_COUNT; app++) {
        if (contains(shortcut(app), x, y)) {
            launch(desktop, app);
            return;
        }
    }
}

static void drag(Desktop *desktop)
{
    DesktopRect bounds = desktop->drag_bounds;
    int dx = desktop->pointer_x - desktop->drag_x;
    int dy = desktop->pointer_y - desktop->drag_y;
    if (desktop->grab_mode == GRAB_MOVE) {
        bounds.x = clamp(bounds.x + dx, 0, DESKTOP_WIDTH - bounds.w);
        bounds.y = clamp(bounds.y + dy, 0, BAR_Y - bounds.h);
    } else {
        bounds.w = clamp(bounds.w + dx, MIN_W, DESKTOP_WIDTH - bounds.x);
        bounds.h = clamp(bounds.h + dy, MIN_H, BAR_Y - bounds.y);
    }
    desktop->windows[desktop->grab_app].bounds = bounds;
}

void desktop_pointer(Desktop *desktop, int x, int y, bool left)
{
    bool pressed = left && !desktop->left;
    desktop->pointer_x = x;
    desktop->pointer_y = y;
    desktop->pointer_visible = contains(screen, x, y);
    desktop->left = left;
    if (desktop->grab_mode != GRAB_NONE) {
        drag(desktop);
        if (!left) desktop->grab_mode = GRAB_NONE;
    } else if (pressed && desktop->pointer_visible) {
        press(desktop);
    }
}

static void cycle_windows(Desktop *desktop, bool reverse)
{
    int focused = focused_app(desktop);
    int first = -1, previous = -1, next = -1;
    for (DesktopApp app = 0; app < APP_COUNT; app++) {
        if (!desktop->windows[app].open) continue;
        if (first < 0) first = app;
        if ((int)app < focused) previous = app;
        if ((int)app > focused && next < 0) next = app;
    }
    if (first < 0) return;
    int chosen = reverse ? previous : next;
    if (chosen < 0) {
        chosen = first;
        if (reverse)
            for (DesktopApp app = 0; app < APP_COUNT; app++)
                if (desktop->windows[app].open) chosen = app;
    }
    launch(desktop, chosen);
}

static void dialog_key(Desktop *desktop, unsigned key)
{
    if (key == KEY_ESC) dismiss_dialog(desktop);
    else if (key == KEY_ENTER || key == KEY_SPACE) {
        if (desktop->power_failed || desktop->confirm_focus) confirm_dialog(desktop);
        else dismiss_dialog(desktop);
    } else if (key == KEY_TAB || key == KEY_LEFT || key == KEY_RIGHT) {
        desktop->confirm_focus = !desktop->confirm_focus;
    }
}

static void menu_key(Desktop *desktop, unsigned key, bool shift)
{
    int count = desktop->menu == MENU_APPS ? APP_COUNT : 2;
    if (key == KEY_ESC) {
        desktop->menu = MENU_NONE;
    } else if (key == KEY_ENTER || key == KEY_SPACE) {
        select_menu_item(desktop, max(0, desktop->menu_item));
    } else if (key == KEY_UP || key == KEY_DOWN || key == KEY_TAB) {
        bool back = key == KEY_UP || (key == KEY_TAB && shift);
        if (desktop->menu_item < 0) desktop->menu_item = back ? count - 1 : 0;
        else desktop->menu_item = (desktop->menu_item + (back ? count - 1 : 1)) % count;
    }
}

void desktop_key(Desktop *desktop, unsigned linux_code, bool shift, bool alt, bool ctrl)
{
    if (desktop->dialog != DESKTOP_POWER_NONE || desktop->power_failed) {
        dialog_key(desktop, linux_code);
        return;
    }

    if (linux_code == KEY_F10 || linux_code == KEY_LEFTMETA || linux_code == KEY_RIGHTMETA) {
        toggle_menu(desktop, shift ? MENU_POWER : MENU_APPS);
        return;
    }
    if (alt && linux_code >= KEY_1 && linux_code <= KEY_4) {
        launch(desktop, linux_code - KEY_1);
        return;
    }
    if (alt && linux_code == KEY_TAB) {
        cycle_windows(desktop, shift);
        return;
    }
    if (desktop->menu != MENU_NONE) {
        menu_key(desktop, linux_code, shift);
        return;
    }

    int app = focused_app(desktop);
    if (app < 0) return;
    if (alt && linux_code == KEY_F4) close_window(desktop, app);
    else if (!alt && app == APP_TERMINAL) terminal_key(linux_code, shift, ctrl);
    else if (!alt && !ctrl) app_key(app, linux_code, shift);
}

DesktopPower desktop_take_power(Desktop *desktop)
{
    DesktopPower pending = desktop->pending;
    desktop->pending = DESKTOP_POWER_NONE;
    return pending;
}

void desktop_power_failed(Desktop *desktop)
{
    desktop->power_failed = true;
}
