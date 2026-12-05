#ifndef ORBIT_APPS_H
#define ORBIT_APPS_H

#include "desktop.h"

void app_render(DesktopApp app, DesktopRect content);
void app_click(DesktopApp app, DesktopRect content, int x, int y);
void app_key(DesktopApp app, unsigned code, bool shift);

#endif
