#ifndef ORBIT_DESKTOP_H
#define ORBIT_DESKTOP_H

#include <stdbool.h>
#include <stdint.h>

enum { DESKTOP_WIDTH = 960, DESKTOP_HEIGHT = 600 };

typedef enum DesktopApp { APP_FILES, APP_NOTES, APP_SYSTEM, APP_TERMINAL, APP_COUNT } DesktopApp;
typedef struct DesktopRect { int x, y, w, h; } DesktopRect;

typedef enum DesktopPower {
    DESKTOP_POWER_NONE, DESKTOP_POWER_RESTART, DESKTOP_POWER_SHUTDOWN
} DesktopPower;

typedef struct DesktopWindow {
    DesktopRect bounds;
    bool open, minimized, maximized;
} DesktopWindow;

typedef struct Desktop {
    DesktopWindow windows[APP_COUNT];
    DesktopApp z_order[APP_COUNT];
    int pointer_x, pointer_y;
    int drag_x, drag_y;
    DesktopRect drag_bounds;
    int grab_app, grab_mode;
    int menu, menu_item;
    DesktopPower dialog, pending;
    bool pointer_visible, left, power_failed, confirm_focus;
} Desktop;

void desktop_init(Desktop *desktop);
bool desktop_renderer_open(int width, int height);
void desktop_renderer_close(void);
void desktop_render(Desktop *desktop, uint32_t *pixels);
void desktop_pointer(Desktop *desktop, int x, int y, bool left);
void desktop_key(Desktop *desktop, unsigned linux_code, bool shift, bool alt, bool ctrl);
DesktopPower desktop_take_power(Desktop *desktop);
void desktop_power_failed(Desktop *desktop);

void desktop_rect(DesktopRect rect, uint32_t color);
void desktop_round(DesktopRect rect, int radius, uint32_t color);
void desktop_text(int x, int y, int scale, uint32_t color, const char *text);
int desktop_text_width(const char *text, int scale);

#endif
