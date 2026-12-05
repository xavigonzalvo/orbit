#ifndef ORBIT_TERMINAL_H
#define ORBIT_TERMINAL_H

#include "desktop.h"

bool terminal_open(void);
void terminal_close(void);
bool terminal_update(void);
void terminal_render(DesktopRect content);
void terminal_key(unsigned code, bool shift, bool ctrl);
int terminal_fd(void);
short terminal_events(void);
int terminal_timeout(void);

#endif
