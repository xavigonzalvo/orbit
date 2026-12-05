#define _GNU_SOURCE
#define _XOPEN_SOURCE 700

#include "terminal.h"
#include "keymap.h"

#include <stddef.h>
#include <string.h>

#ifdef __linux__
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#endif

enum {
    COLUMNS = DESKTOP_WIDTH / 6, ROWS = DESKTOP_HEIGHT / 12, PARAMS = 8,
    DARK = 0x112034, BRIGHT = 0xD8E8ED, DIM = 0x91ADC6, MINT = 0x69D0B0
};
static char cells[ROWS][COLUMNS];
static const char *message = "Press Enter to start the shell.";
static int columns = 80;
static int rows = 24;
static int row, column, saved_row, saved_column;
static bool wrap, cursor_visible;

#ifdef __linux__
static int master = -1;
static pid_t shell = -1;
enum { CLOSE_GRACE_MS = 200, REAP_POLL_MS = 20, INPUT_CAPACITY = 4096 };
static int64_t close_deadline;
static bool closing, close_escalated, reopen;
static char input_queue[INPUT_CAPACITY];
static size_t input_start, input_end;
enum EscapeState { TEXT, ESCAPE, SEQUENCE, CONTROL_STRING, STRING_END, CHARSET };
static enum EscapeState input_state;
static int parameters[PARAMS], parameter_index;
static bool private_mode, invalid_sequence;

static int bounded(int value, int maximum)
{
    if (value < 0) return 0;
    return value > maximum ? maximum : value;
}

static void move_cursor(int y, int x)
{
    row = bounded(y, rows - 1);
    column = bounded(x, columns - 1);
    wrap = false;
}

static void line_down(void)
{
    wrap = false;
    if (row + 1 < rows) {
        row++;
        return;
    }
    memmove(cells, cells + 1, (size_t)(rows - 1) * sizeof cells[0]);
    memset(cells[row], 0, sizeof cells[row]);
}

static void printable(unsigned char character)
{
    if (wrap) {
        line_down();
        column = 0;
    }
    cells[row][column] = (char)character;
    if (column + 1 < columns) column++;
    else wrap = true;
}

static void erase_line(int mode)
{
    if (mode == 0) memset(cells[row] + column, 0, (size_t)(columns - column));
    else if (mode == 1) memset(cells[row], 0, (size_t)(column + 1));
    else if (mode == 2) memset(cells[row], 0, sizeof cells[row]);
}

static void erase_screen(int mode)
{
    erase_line(mode);
    if (mode == 0 && row + 1 < rows)
        memset(cells + row + 1, 0, (size_t)(rows - row - 1) * sizeof cells[0]);
    else if (mode == 1)
        memset(cells, 0, (size_t)row * sizeof cells[0]);
    else if (mode == 2 || mode == 3)
        memset(cells, 0, sizeof cells);
}

static void edit_line(unsigned char command, int count)
{
    count = bounded(count, columns - column);
    char *start = cells[row] + column;
    size_t retain = (size_t)(columns - column - count);
    if (command == 'P') {
        memmove(start, start + count, retain);
        memset(start + retain, 0, (size_t)count);
    } else if (command == '@') {
        memmove(start + count, start, retain);
        memset(start, 0, (size_t)count);
    } else {
        memset(start, 0, (size_t)count);
    }
}

static void finish_sequence(unsigned char command)
{
    if (invalid_sequence) return;
    if (private_mode) {
        if (parameters[0] == 25 && (command == 'h' || command == 'l'))
            cursor_visible = command == 'h';
        return;
    }
    int count = parameters[0] ? parameters[0] : 1;
    int x = parameters[1] ? parameters[1] : 1;
    switch (command) {
    case 'A': move_cursor(row - count, column); break;
    case 'B': move_cursor(row + count, column); break;
    case 'C': move_cursor(row, column + count); break;
    case 'D': move_cursor(row, column - count); break;
    case 'E': move_cursor(row + count, 0); break;
    case 'F': move_cursor(row - count, 0); break;
    case 'G': move_cursor(row, count - 1); break;
    case 'H': case 'f': move_cursor(count - 1, x - 1); break;
    case 'J': erase_screen(parameters[0]); break;
    case 'K': erase_line(parameters[0]); break;
    case 'P': case '@': case 'X': edit_line(command, count); break;
    case 'd': move_cursor(count - 1, column); break;
    case 's': saved_row = row; saved_column = column; break;
    case 'u': move_cursor(saved_row, saved_column); break;
    }
}

static void receive(unsigned char character)
{
    if (input_state == CONTROL_STRING || input_state == STRING_END) {
        if (character == '\a' || (input_state == STRING_END && character == '\\'))
            input_state = TEXT;
        else input_state = character == 27 ? STRING_END : CONTROL_STRING;
        return;
    }
    if (character == 27) {
        input_state = ESCAPE;
        return;
    }
    if (input_state == ESCAPE) {
        input_state = TEXT;
        if (character == '[') {
            memset(parameters, 0, sizeof parameters);
            parameter_index = 0;
            private_mode = invalid_sequence = false;
            input_state = SEQUENCE;
        } else if (character == ']' || character == 'P' || character == '^' || character == '_') {
            input_state = CONTROL_STRING;
        } else if (character == '(' || character == ')') {
            input_state = CHARSET;
        } else if (character == '7') {
            saved_row = row;
            saved_column = column;
        } else if (character == '8') {
            move_cursor(saved_row, saved_column);
        } else if (character == 'D' || character == 'E') {
            line_down();
            if (character == 'E') column = 0;
        } else if (character == 'c') {
            erase_screen(2);
            move_cursor(0, 0);
        }
        return;
    }
    if (input_state == CHARSET) {
        input_state = TEXT;
        return;
    }
    if (input_state == SEQUENCE) {
        if (character == '?' && parameter_index == 0 && parameters[0] == 0)
            private_mode = true;
        else if (character == ';') {
            if (parameter_index < PARAMS - 1) parameter_index++;
            else invalid_sequence = true;
        } else if (character >= '0' && character <= '9') {
            int *number = &parameters[parameter_index];
            if (*number < 1000) *number = *number * 10 + character - '0';
        } else if (character >= 0x40 && character <= 0x7e) {
            finish_sequence(character);
            input_state = TEXT;
        } else {
            invalid_sequence = true;
        }
        return;
    }
    if (character == '\n' || character == '\v' || character == '\f') line_down();
    else if (character == '\r') move_cursor(row, 0);
    else if (character == '\b') move_cursor(row, wrap ? column : column - 1);
    else if (character == '\t') move_cursor(row, (column / 8 + 1) * 8);
    else if (character >= 0x20 && character < 0x7f) printable(character);
    else if (character >= 0xa0) printable('?');
}

static void session_size(void)
{
    if (master >= 0) {
        struct winsize size = {.ws_col = (unsigned short)columns, .ws_row = (unsigned short)rows};
        (void)ioctl(master, TIOCSWINSZ, &size);
    }
}

static void run_shell(int fd, int slave)
{
    close(fd);
    if (setsid() < 0 || ioctl(slave, TIOCSCTTY, 0) < 0) _exit(127);
    for (int stream = 0; stream < 3; stream++)
        if (dup2(slave, stream) < 0) _exit(127);
    if (slave > 2) close(slave);
    if (chdir("/home/orbit") == 0) (void)setenv("HOME", "/home/orbit", 1);
    (void)setenv("TERM", "dumb", 1);
    (void)setenv("PS1", "orbit% ", 1);
    (void)setenv("LC_ALL", "C", 1);
    (void)setenv("ENV", "", 1);
    execl("/bin/sh", "sh", "-i", (char *)NULL);
    _exit(127);
}

static int64_t monotonic_ms(void)
{
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) < 0) return 0;
    return (int64_t)time.tv_sec * 1000 + time.tv_nsec / 1000000;
}

static void signal_session(int signal)
{
    /*
     * The interactive shell assigns separate process groups to jobs.
     * Keep the child unreaped until this scan finishes, so the session
     * ID cannot be recycled as another process's session in the meantime.
     */
    DIR *proc = opendir("/proc");
    if (proc) {
        struct dirent *entry;
        while ((entry = readdir(proc)) != NULL) {
            char *end;
            long pid = strtol(entry->d_name, &end, 10);
            if (*end || pid <= 0 || pid > INT32_MAX || pid == shell) continue;
            /*
             * A process may exit between getsid() and kill(). Hold a
             * pidfd across both operations to avoid signaling a reused PID.
             */
            int process = syscall(SYS_pidfd_open, (pid_t)pid, 0);
            if (process < 0) continue;
            if (getsid((pid_t)pid) == shell)
                (void)syscall(SYS_pidfd_send_signal, process, signal, NULL, 0);
            close(process);
        }
        closedir(proc);
    }
    /* Our direct child retains its PID until we reap it. */
    (void)kill(shell, signal);
}

static void begin_close(void)
{
    if (master >= 0) close(master);
    master = -1;
    cursor_visible = false;
    input_start = input_end = 0;
    if (shell > 0 && !closing) {
        closing = true;
        close_escalated = false;
        close_deadline = monotonic_ms() + CLOSE_GRACE_MS;
        signal_session(SIGHUP);
    }
}

static bool advance_close(void)
{
    if (!closing || monotonic_ms() < close_deadline) return false;
    if (!close_escalated) {
        signal_session(SIGKILL);
        close_escalated = true;
    }
    pid_t result = waitpid(shell, NULL, WNOHANG);
    if (result == 0 || (result < 0 && errno != ECHILD)) return false;
    shell = -1;
    closing = false;
    bool start_again = reopen;
    reopen = false;
    if (start_again) (void)terminal_open();
    return start_again;
}

bool terminal_open(void)
{
    if (master >= 0) return true;
    if (closing) {
        reopen = true;
        message = "Waiting for the previous shell to close.";
        return true;
    }
    memset(cells, 0, sizeof cells);
    row = column = saved_row = saved_column = 0;
    cursor_visible = true;
    wrap = false;
    input_state = TEXT;
    message = NULL;

    int fd = open("/dev/pts/ptmx", O_RDWR | O_NOCTTY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) fd = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC | O_NONBLOCK);
    char path[128];
    if (fd < 0 || grantpt(fd) != 0 || unlockpt(fd) != 0 || ptsname_r(fd, path, sizeof path) != 0) {
        if (fd >= 0) close(fd);
        cursor_visible = false;
        message = "Unable to open a pseudoterminal. Press Enter to retry.";
        return false;
    }
    int slave = open(path, O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (slave < 0) {
        close(fd);
        cursor_visible = false;
        message = "Unable to open the shell terminal. Press Enter to retry.";
        return false;
    }
    master = fd;
    session_size();
    shell = fork();
    if (shell == 0) run_shell(fd, slave);
    close(slave);
    if (shell < 0) {
        begin_close();
        message = "Unable to start the shell. Press Enter to retry.";
        return false;
    }
    return true;
}

void terminal_close(void)
{
    reopen = false;
    begin_close();
    message = "Press Enter to start the shell.";
}

static void flush_keys(void)
{
    while (input_start < input_end) {
        ssize_t sent = write(master, input_queue + input_start, input_end - input_start);
        if (sent > 0) input_start += (size_t)sent;
        else if (sent >= 0 || errno != EINTR) return;
    }
    input_start = input_end = 0;
}

bool terminal_update(void)
{
    if (master < 0) return advance_close();
    if (input_start < input_end) flush_keys();
    bool changed = false;
    for (int block = 0; block < 8; block++) {
        unsigned char buffer[2048];
        ssize_t count = read(master, buffer, sizeof buffer);
        if (count > 0) {
            for (ssize_t i = 0; i < count; i++) receive(buffer[i]);
            changed = true;
        } else if (count < 0 && errno == EINTR) {
            continue;
        } else if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            break;
        } else {
            begin_close();
            message = "Shell exited. Press Enter to restart.";
            changed = true;
            break;
        }
    }
    return changed;
}

int terminal_fd(void)
{
    return master;
}

short terminal_events(void)
{
    return POLLIN | (input_start < input_end ? POLLOUT : 0);
}

int terminal_timeout(void)
{
    if (!closing) return -1;
    int64_t remaining = close_deadline - monotonic_ms();
    if (remaining > 0) return (int)remaining;
    return close_escalated ? REAP_POLL_MS : 0;
}

static void send_keys(const char *text, size_t size)
{
    if (master < 0) return;
    if (size > sizeof input_queue - input_end && input_start) {
        input_end -= input_start;
        memmove(input_queue, input_queue + input_start, input_end);
        input_start = 0;
    }
    /* A wedged child cannot make the GUI buffer input without a limit. */
    if (size > sizeof input_queue - input_end) return;
    memcpy(input_queue + input_end, text, size);
    input_end += size;
    flush_keys();
}

void terminal_key(unsigned code, bool shift, bool ctrl)
{
    if (master < 0) {
        if (code == 28 || code == 96) (void)terminal_open();
        return;
    }
    const char *sequence = NULL;
    switch (code) {
    case 1: sequence = "\033"; break;
    case 14: sequence = "\177"; break;
    case 15: sequence = "\t"; break;
    case 28: case 96: sequence = "\r"; break;
    case 102: sequence = "\033[H"; break;
    case 103: sequence = "\033[A"; break;
    case 104: sequence = "\033[5~"; break;
    case 105: sequence = "\033[D"; break;
    case 106: sequence = "\033[C"; break;
    case 107: sequence = "\033[F"; break;
    case 108: sequence = "\033[B"; break;
    case 109: sequence = "\033[6~"; break;
    case 110: sequence = "\033[2~"; break;
    case 111: sequence = "\033[3~"; break;
    }
    if (sequence) {
        send_keys(sequence, strlen(sequence));
        return;
    }
    char value = orbit_printable_key(code, shift);
    if (!value) return;
    if (ctrl) {
        if (value == ' ') value = '\0';
        else if (value >= 'a' && value <= 'z') value -= 'a' - 1;
        else if (value >= '@' && value <= '_') value -= '@';
        else if (value == '?') value = '\177';
        else return;
    }
    send_keys(&value, 1);
}

static void resize_grid(int next_rows, int next_columns)
{
    if (rows == next_rows && columns == next_columns) return;
    if (row >= next_rows) {
        int dropped = row - next_rows + 1;
        memmove(cells, cells + dropped, (size_t)(rows - dropped) * sizeof cells[0]);
        memset(cells + rows - dropped, 0, (size_t)dropped * sizeof cells[0]);
        row -= dropped;
    }
    if (next_rows < rows)
        memset(cells + next_rows, 0, (size_t)(rows - next_rows) * sizeof cells[0]);
    if (next_columns < columns)
        for (int y = 0; y < rows; y++)
            memset(cells[y] + next_columns, 0, (size_t)(columns - next_columns));
    rows = next_rows;
    columns = next_columns;
    move_cursor(row, column);
    session_size();
}
#else
bool terminal_open(void)
{
    message = "The shell is available in the Linux guest.";
    return false;
}
void terminal_close(void) {}
bool terminal_update(void) { return false; }
int terminal_fd(void) { return -1; }
short terminal_events(void) { return 0; }
int terminal_timeout(void) { return -1; }
void terminal_key(unsigned code, bool shift, bool ctrl)
{
    (void)shift;
    (void)ctrl;
    if (code == 28) (void)terminal_open();
}
#endif

static void title(DesktopRect r, const char *help)
{
    desktop_rect(r, 0xEAF0F7);
    desktop_round((DesktopRect){r.x + 14, r.y + 13, 4, 26}, 2, MINT);
    desktop_text(r.x + 25, r.y + 14, 2, 0x202B42, "Terminal");
    if (r.w >= 342) desktop_text(r.x + r.w - 176, r.y + 20, 1, 0x4E6587, help);
}

void terminal_render(DesktopRect r)
{
    title(r, "BusyBox shell");
    DesktopRect viewport = {r.x + 12, r.y + 43, r.w - 24, r.h - 55};
    desktop_round(viewport, 7, DARK);
    int left = viewport.x + 8, top = viewport.y + 8;
#ifdef __linux__
    resize_grid(1 + bounded((viewport.h - 16) / 12 - 1, ROWS - 1),
                1 + bounded((viewport.w - 16) / 6 - 1, COLUMNS - 1));
    for (int y = 0; y < rows; y++) {
        char line[COLUMNS + 1];
        int end = columns;
        while (end > 0 && !cells[y][end - 1]) end--;
        for (int x = 0; x < end; x++) line[x] = cells[y][x] ? cells[y][x] : ' ';
        line[end] = '\0';
        if (end) desktop_text(left, top + y * 12, 1, BRIGHT, line);
    }
    if (cursor_visible)
        desktop_rect((DesktopRect){left + column * 6, top + row * 12 + 8, 5, 1}, MINT);
    if (message)
        desktop_text(left, top + (rows - 1) * 12, 1, DIM, message);
#else
    desktop_text(left, top, 1, DIM, message);
    (void)cells;
    (void)columns;
    (void)rows;
    (void)row;
    (void)column;
    (void)saved_row;
    (void)saved_column;
    (void)wrap;
    (void)cursor_visible;
#endif
}
