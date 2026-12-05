#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include "apps.h"
#include "keymap.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

/* Linux evdev codes are also used by desktop interaction fixtures on macOS. */
enum {
    KEY_ESCAPE = 1, KEY_BACKSPACE = 14, KEY_ENTER = 28, KEY_F5 = 63, KEY_HOME = 102,
    KEY_UP = 103, KEY_LEFT = 105, KEY_RIGHT = 106, KEY_END = 107,
    KEY_DOWN = 108, KEY_DELETE = 111
};

enum {
    INK = 0x202B42, SUBTLE = 0x576883, HAIRLINE = 0xE1E8F4,
    WHITE = 0xFFFFFF, PAPER = 0xF6F8FC,
    BLUE = 0x5595E8, MINT = 0x42B7A5, PURPLE = 0x916CF2,
    BLUE_TINT = 0xE7F1FE
};

enum { MAX_ENTRIES = 128, NAME_SIZE = 256, PATH_SIZE = 1024, FILE_ROW = 22, PREVIEW_LIMIT = 1536 };
struct entry { char name[NAME_SIZE]; bool directory; };
static struct {
    char path[PATH_SIZE];
    struct entry entries[MAX_ENTRIES];
    int count, selected, first, visible;
    char preview[PREVIEW_LIMIT + 1];
    const char *preview_message;
    int preview_first, preview_lines, preview_rows;
    bool ready, unreadable, truncated, preview_open;
} files = {.path = "/", .selected = -1};

enum { NOTES_CAPACITY = 4096, NOTE_ROW = 12 };
static struct {
    char text[NOTES_CAPACITY];
    int length, caret, first, columns, rows;
} notes;

static bool hit(DesktopRect rect, int x, int y)
{
    return x >= rect.x && x < rect.x + rect.w && y >= rect.y && y < rect.y + rect.h;
}

static void text_fit(int x, int y, int width, int scale, uint32_t color, const char *text)
{
    char line[256];
    int cells = width / (6 * scale);
    if (cells < 1) return;
    if (cells > (int)sizeof line - 1) cells = (int)sizeof line - 1;
    size_t length = strlen(text);
    if (length <= (size_t)cells) {
        desktop_text(x, y, scale, color, text);
        return;
    }
    memcpy(line, text, (size_t)cells);
    int dots = cells >= 3 ? 3 : 1;
    memset(line + cells - dots, '.', (size_t)dots);
    line[cells] = '\0';
    desktop_text(x, y, scale, color, line);
}

static void top(DesktopRect r, uint32_t accent, const char *title, const char *subtitle)
{
    desktop_rect(r, PAPER);
    desktop_round((DesktopRect){r.x + 14, r.y + 13, 4, 29}, 2, accent);
    text_fit(r.x + 25, r.y + 13, r.w - 38, 2, INK, title);
    text_fit(r.x + 25, r.y + 34, r.w - 38, 1, SUBTLE, subtitle);
}

static int entry_compare(const void *left, const void *right)
{
    const struct entry *a = left;
    const struct entry *b = right;
    if (a->directory != b->directory) return a->directory ? -1 : 1;
    return strcmp(a->name, b->name);
}

static bool file_path(char path[PATH_SIZE], const char *name)
{
    int characters = snprintf(path, PATH_SIZE, "%s%s%s", files.path,
                              strcmp(files.path, "/") == 0 ? "" : "/", name);
    return characters >= 0 && characters < PATH_SIZE;
}

static void load_files(void)
{
    files.ready = true;
    files.count = 0;
    files.first = 0;
    files.selected = -1;
    files.truncated = false;
    DIR *directory = opendir(files.path);
    files.unreadable = directory == NULL;
    if (!directory) return;
    struct dirent *entry;
    while ((entry = readdir(directory))) {
        if (entry->d_name[0] == '.') continue;
        if (files.count == MAX_ENTRIES) {
            files.truncated = true;
            break;
        }
        struct entry *item = &files.entries[files.count++];
        snprintf(item->name, sizeof item->name, "%s", entry->d_name);
        char path[PATH_SIZE];
        struct stat status;
        item->directory = file_path(path, entry->d_name) && stat(path, &status) == 0 &&
                          S_ISDIR(status.st_mode);
    }
    closedir(directory);
    qsort(files.entries, (size_t)files.count, sizeof files.entries[0], entry_compare);
}

static void file_select(int index)
{
    if (index < 0 || index >= files.count) return;
    files.selected = index;
    if (index < files.first) files.first = index;
    if (index >= files.first + files.visible)
        files.first = index - files.visible + 1;
}

static void refresh_files(void)
{
    char selected_name[NAME_SIZE] = "";
    int previous_first = files.first;
    if (files.selected >= 0)
        memcpy(selected_name, files.entries[files.selected].name, sizeof selected_name);
    load_files();
    files.first = previous_first;
    if (*selected_name) {
        for (int i = 0; i < files.count; i++) {
            if (strcmp(files.entries[i].name, selected_name) == 0) {
                file_select(i);
                break;
            }
        }
    }
}

static void file_up(void)
{
    char *slash = strrchr(files.path, '/');
    if (slash == files.path) slash++;
    *slash = '\0';
    load_files();
}

static void read_preview(const char *path)
{
    struct stat root, entry, opened;
    if (stat("/", &root) != 0 || lstat(path, &entry) != 0 ||
        entry.st_dev != root.st_dev || !S_ISREG(entry.st_mode)) {
        files.preview_message = "Preview is available for regular text files on the system volume.";
        return;
    }
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    if (fd < 0) {
        files.preview_message = "This file could not be opened.";
        return;
    }
    ssize_t size = -1;
    if (fstat(fd, &opened) == 0 && S_ISREG(opened.st_mode) &&
        opened.st_dev == entry.st_dev && opened.st_ino == entry.st_ino)
        size = read(fd, files.preview, PREVIEW_LIMIT);
    close(fd);
    if (size <= 0) {
        files.preview_message = size == 0 ? "This file is empty." : "This file could not be read.";
        return;
    }
    for (ssize_t i = 0; i < size; i++) {
        unsigned char c = (unsigned char)files.preview[i];
        if (c == '\t' || c == '\r') files.preview[i] = ' ';
        else if (c != '\n' && (c < 32 || c > 126)) {
            files.preview_message = "This file does not contain plain ASCII text.";
            return;
        }
    }
    files.preview[size] = '\0';
}

static void file_open(void)
{
    if (files.selected < 0) return;
    const struct entry *entry = &files.entries[files.selected];
    char path[PATH_SIZE];
    if (!file_path(path, entry->name)) return;
    if (entry->directory) {
        memcpy(files.path, path, strlen(path) + 1);
        load_files();
    } else {
        files.preview_open = true;
        files.preview_first = 0;
        files.preview_message = NULL;
        read_preview(path);
    }
}

static DesktopRect file_panel(DesktopRect r)
{
    return (DesktopRect){r.x + 13, r.y + 78, r.w - 26, r.h - 107};
}

static DesktopRect file_up_button(DesktopRect r)
{
    return (DesktopRect){r.x + 13, r.y + 51, 35, 21};
}

static DesktopRect file_open_button(DesktopRect r)
{
    return (DesktopRect){r.x + r.w - 67, r.y + 51, 54, 21};
}

static void button(DesktopRect r, const char *label, bool active)
{
    desktop_round(r, 5, active ? BLUE_TINT : HAIRLINE);
    desktop_text(r.x + (r.w - desktop_text_width(label, 1)) / 2, r.y + 7,
                 1, active ? INK : SUBTLE, label);
}

static void file_icon(int x, int y, bool directory)
{
    if (directory) {
        desktop_round((DesktopRect){x, y, 9, 5}, 2, 0xE7A643);
        desktop_round((DesktopRect){x, y + 3, 14, 8}, 2, 0xF1B958);
    } else {
        desktop_round((DesktopRect){x + 2, y, 9, 12}, 2, 0xA7BBDB);
        desktop_rect((DesktopRect){x + 4, y + 4, 5, 1}, WHITE);
        desktop_rect((DesktopRect){x + 4, y + 7, 4, 1}, WHITE);
    }
}

static void draw_preview(DesktopRect r)
{
    const struct entry *entry = &files.entries[files.selected];
    top(r, BLUE, entry->name, "Read-only file preview");
    button(file_up_button(r), "Back", true);
    DesktopRect panel = file_panel(r);
    desktop_round(panel, 6, WHITE);
    if (files.preview_message) {
        text_fit(panel.x + 10, panel.y + 12, panel.w - 20, 1, SUBTLE, files.preview_message);
        return;
    }

    int columns = (panel.w - 20) / 6;
    int rows = (panel.h - 18) / NOTE_ROW;
    files.preview_rows = rows;
    const char *start = files.preview;
    char line[DESKTOP_WIDTH / 6 + 1];
    int index = 0;
    while (*start) {
        int length = 0;
        while (start[length] && start[length] != '\n' && length < columns) length++;
        int row = index - files.preview_first;
        if (row >= 0 && row < rows) {
            memcpy(line, start, (size_t)length);
            line[length] = '\0';
            desktop_text(panel.x + 10, panel.y + 10 + row * NOTE_ROW, 1, INK, line);
        }
        index++;
        start += length;
        if (*start == '\n') start++;
    }
    files.preview_lines = index;
    desktop_text(panel.x, r.y + r.h - 18, 1, SUBTLE,
                 index > rows ? "Arrow keys scroll" : "Escape to return");
}

static void draw_files(DesktopRect r)
{
    if (!files.ready) load_files();
    if (files.preview_open) {
        draw_preview(r);
        return;
    }
    top(r, BLUE, "Files", "Browse the system volume");
    DesktopRect panel = file_panel(r);
    DesktopRect up = file_up_button(r);
    DesktopRect open = file_open_button(r);
    button(up, "Up", strcmp(files.path, "/") != 0);
    button(open, "Open", files.selected >= 0);
    DesktopRect address = {up.x + up.w + 6, up.y, open.x - up.x - up.w - 12, up.h};
    desktop_round(address, 5, WHITE);
    text_fit(address.x + 8, address.y + 7, address.w - 16, 1, INK, files.path);

    desktop_round(panel, 6, WHITE);
    int type_x = panel.x + panel.w - 57;
    desktop_text(panel.x + 10, panel.y + 8, 1, SUBTLE, "Name");
    desktop_text(type_x, panel.y + 8, 1, SUBTLE, "Type");
    desktop_rect((DesktopRect){panel.x + 7, panel.y + 21, panel.w - 14, 1}, HAIRLINE);
    files.visible = (panel.h - 22) / FILE_ROW;
    if (files.visible < 1) files.visible = 1;
    if (files.selected >= 0) file_select(files.selected);
    int last = files.count > files.visible ? files.count - files.visible : 0;
    if (files.first > last) files.first = last;
    for (int row = 0; row < files.visible && files.first + row < files.count; row++) {
        int index = files.first + row;
        const struct entry *entry = &files.entries[index];
        int y = panel.y + 22 + row * FILE_ROW;
        if (index == files.selected)
            desktop_round((DesktopRect){panel.x + 4, y + 1, panel.w - 8, FILE_ROW - 2}, 3, BLUE_TINT);
        file_icon(panel.x + 10, y + 5, entry->directory);
        text_fit(panel.x + 32, y + 8, type_x - panel.x - 37, 1, INK, entry->name);
        desktop_text(type_x, y + 8, 1, SUBTLE, entry->directory ? "Folder" : "File");
    }
    if (!files.count)
        desktop_text(panel.x + 10, panel.y + 33, 1, SUBTLE,
                     files.unreadable ? "Folder unavailable" : "This folder is empty");
    char status[64];
    snprintf(status, sizeof status, "%d%s %s", files.count, files.truncated ? "+" : "",
             files.count == 1 ? "item" : "items");
    desktop_text(panel.x, r.y + r.h - 18, 1, SUBTLE, status);
    const char *hint = files.count > files.visible ? "Arrows scroll  F5 refresh" : "F5 refresh";
    desktop_text(panel.x + panel.w - desktop_text_width(hint, 1), r.y + r.h - 18, 1, SUBTLE, hint);
    if (files.count > files.visible) {
        int track = panel.h - 26;
        int thumb = track * files.visible / files.count;
        if (thumb < 7) thumb = 7;
        int y = panel.y + 23 + (track - thumb) * files.first / (files.count - files.visible);
        desktop_round((DesktopRect){panel.x + panel.w - 5, y, 3, thumb}, 1, 0xADBDDA);
    }
}

static void click_files(DesktopRect r, int x, int y)
{
    if (files.preview_open) {
        if (hit(file_up_button(r), x, y)) files.preview_open = false;
        return;
    }
    if (hit(file_up_button(r), x, y)) {
        if (strcmp(files.path, "/") != 0) file_up();
        return;
    }
    if (hit(file_open_button(r), x, y)) {
        file_open();
        return;
    }
    DesktopRect panel = file_panel(r);
    panel.y += 22;
    panel.h -= 22;
    if (!hit(panel, x, y)) return;
    if (x >= panel.x + panel.w - 9 && files.count > files.visible) {
        int last = files.count - files.visible;
        files.first = (y - panel.y) * last / (panel.h - 1);
        files.selected = -1;
    } else {
        int index = files.first + (y - panel.y) / FILE_ROW;
        if (index < files.first + files.visible) file_select(index);
    }
}

static void key_files(unsigned code)
{
    if (files.preview_open) {
        if (code == KEY_ESCAPE || code == KEY_BACKSPACE) files.preview_open = false;
        else if (!files.preview_message && code == KEY_UP && files.preview_first > 0)
            files.preview_first--;
        else if (!files.preview_message && code == KEY_DOWN &&
                 files.preview_first + files.preview_rows < files.preview_lines)
            files.preview_first++;
        return;
    }
    if (code == KEY_F5) refresh_files();
    else if (code == KEY_UP) file_select(files.selected - 1);
    else if (code == KEY_DOWN) file_select(files.selected < 0 ? files.first : files.selected + 1);
    else if (code == KEY_HOME) file_select(0);
    else if (code == KEY_END) file_select(files.count - 1);
    else if (code == KEY_ENTER) file_open();
    else if (code == KEY_BACKSPACE && strcmp(files.path, "/") != 0) file_up();
}

static DesktopRect editor(DesktopRect r)
{
    return (DesktopRect){r.x + 13, r.y + 51, r.w - 26, r.h - 79};
}

static int next_line(int start)
{
    int end = start;
    while (end < notes.length && end - start < notes.columns && notes.text[end] != '\n')
        end++;
    return end < notes.length && notes.text[end] == '\n' ? end + 1 : end;
}

static int position_at(int line, int column)
{
    int start = 0;
    for (int i = 0; i < line && start < notes.length; i++) start = next_line(start);
    int end = next_line(start);
    if (end > start && notes.text[end - 1] == '\n') end--;
    return column > end - start ? end : start + column;
}

static void caret_location(int *line, int *column)
{
    int start = 0;
    *line = 0;
    while (start < notes.caret) {
        int next = next_line(start);
        if (next > notes.caret) break;
        if (next == notes.caret && notes.text[next - 1] != '\n' &&
            (next == notes.length && next - start < notes.columns))
            break;
        start = next;
        (*line)++;
    }
    *column = notes.caret - start;
}

static void draw_notes(DesktopRect r)
{
    top(r, MINT, "Notes", "Scratchpad for this session");
    DesktopRect area = editor(r);
    desktop_round(area, 6, WHITE);
    notes.columns = (area.w - 24) / 6;
    notes.rows = (area.h - 20) / NOTE_ROW;
    if (notes.columns < 1) notes.columns = 1;
    if (notes.rows < 1) notes.rows = 1;
    int line, column;
    caret_location(&line, &column);
    if (notes.first > line) notes.first = line;
    if (line >= notes.first + notes.rows) notes.first = line - notes.rows + 1;
    int start = position_at(notes.first, 0);
    for (int row = 0; row < notes.rows; row++) {
        const int y = area.y + 10 + row * NOTE_ROW;
        desktop_rect((DesktopRect){area.x + 9, y + 10, area.w - 18, 1}, HAIRLINE);
        if (start < notes.length) {
            char value[NOTES_CAPACITY];
            int end = next_line(start);
            int length = end - start;
            if (length > 0 && notes.text[end - 1] == '\n') length--;
            memcpy(value, notes.text + start, (size_t)length);
            value[length] = '\0';
            desktop_text(area.x + 12, y, 1, INK, value);
            start = end;
        }
    }
    if (!notes.length)
        desktop_text(area.x + 17, area.y + 10, 1, SUBTLE, "Start typing");
    desktop_rect((DesktopRect){area.x + 12 + column * 6,
                               area.y + 9 + (line - notes.first) * NOTE_ROW,
                               1, 10}, 0x208E82);
    char status[32];
    snprintf(status, sizeof status, "%d characters", notes.length);
    desktop_text(area.x, r.y + r.h - 17, 1, SUBTLE, status);
}

static void key_notes(unsigned code, bool shift)
{
    if (!notes.columns) return;
    int line, column;
    caret_location(&line, &column);
    if (code == KEY_LEFT) {
        if (notes.caret > 0) notes.caret--;
    } else if (code == KEY_RIGHT) {
        if (notes.caret < notes.length) notes.caret++;
    } else if (code == KEY_UP || code == KEY_DOWN) {
        if (code == KEY_DOWN || line > 0)
            notes.caret = position_at(line + (code == KEY_UP ? -1 : 1), column);
    } else if (code == KEY_HOME || code == KEY_END) {
        notes.caret = position_at(line, code == KEY_HOME ? 0 : notes.columns);
    } else if (code == KEY_BACKSPACE || code == KEY_DELETE) {
        int remove = notes.caret - (code == KEY_BACKSPACE);
        if (remove >= 0 && remove < notes.length) {
            memmove(notes.text + remove, notes.text + remove + 1, (size_t)(notes.length - remove));
            notes.length--;
            notes.caret = remove;
        }
    } else {
        char typed = code == KEY_ENTER ? '\n' : orbit_printable_key(code, shift);
        if (typed && notes.length < NOTES_CAPACITY - 1) {
            memmove(notes.text + notes.caret + 1, notes.text + notes.caret,
                    (size_t)(notes.length - notes.caret + 1));
            notes.text[notes.caret++] = typed;
            notes.length++;
        }
    }
}

static void click_notes(DesktopRect r, int x, int y)
{
    DesktopRect area = editor(r);
    if (!hit(area, x, y) || !notes.columns) return;
    int column = x > area.x + 12 ? (x - area.x - 12 + 3) / 6 : 0;
    int row = y > area.y + 10 ? (y - area.y - 10) / NOTE_ROW : 0;
    notes.caret = position_at(notes.first + row, column);
}

static void uptime(char *value, size_t size)
{
#ifdef __linux__
    FILE *file = fopen("/proc/uptime", "r");
    if (!file) return;
    unsigned long seconds;
    if (fscanf(file, "%lu", &seconds) == 1)
        snprintf(value, size, "%lu h %02lu m %02lu s", seconds / 3600,
                 seconds / 60 % 60, seconds % 60);
    fclose(file);
#else
    (void)value;
    (void)size;
#endif
}

static void memory(char *value, size_t size)
{
#ifdef __linux__
    FILE *file = fopen("/proc/meminfo", "r");
    if (!file) return;
    unsigned long total = 0, available = 0;
    char line[128];
    while (fgets(line, sizeof line, file)) {
        if (sscanf(line, "MemTotal: %lu", &total) == 1) continue;
        if (sscanf(line, "MemAvailable: %lu", &available) == 1) break;
    }
    fclose(file);
    if (total) snprintf(value, size, "%lu / %lu MiB free", available / 1024, total / 1024);
#else
    (void)value;
    (void)size;
#endif
}

static void metric(DesktopRect r, const char *label, const char *value)
{
    desktop_round(r, 6, WHITE);
    desktop_text(r.x + 10, r.y + 8, 1, SUBTLE, label);
    text_fit(r.x + 10, r.y + 22, r.w - 20, 1, INK, value);
}

static void draw_system(DesktopRect r)
{
    top(r, PURPLE, "System info", "Orbit Desktop 0.2");
    struct utsname system;
    char kernel[160] = "Unavailable";
    const char *architecture = "Unavailable";
    if (uname(&system) == 0) {
        snprintf(kernel, sizeof kernel, "%s %s", system.sysname, system.release);
        architecture = system.machine;
    }
    char time[48] = "Unavailable", ram[48] = "Unavailable";
    uptime(time, sizeof time);
    memory(ram, sizeof ram);
    const int margin = 13, gap = 7, y = r.y + 51;
    const int width = (r.w - 2 * margin - gap) / 2;
    const int height = (r.h - 51 - 12 - gap) / 2;
    metric((DesktopRect){r.x + margin, y, width, height}, "Kernel", kernel);
    metric((DesktopRect){r.x + margin + width + gap, y, width, height}, "Architecture", architecture);
    metric((DesktopRect){r.x + margin, y + height + gap, width, height}, "Uptime", time);
    metric((DesktopRect){r.x + margin + width + gap, y + height + gap, width, height},
           "Memory", ram);
}

void app_render(DesktopApp app, DesktopRect content)
{
    if (app == APP_FILES) draw_files(content);
    else if (app == APP_NOTES) draw_notes(content);
    else if (app == APP_SYSTEM) draw_system(content);
}

void app_click(DesktopApp app, DesktopRect content, int x, int y)
{
    if (app == APP_FILES) click_files(content, x, y);
    else if (app == APP_NOTES) click_notes(content, x, y);
}

void app_key(DesktopApp app, unsigned code, bool shift)
{
    if (app == APP_FILES) key_files(code);
    else if (app == APP_NOTES) key_notes(code, shift);
}
