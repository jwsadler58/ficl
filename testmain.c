/*
** stub main for testing FICL under a Posix compliant OS
** $Id: testmain.c,v 1.11 2001-10-28 10:59:19-08 jsadler Exp jsadler $
*/
/*
** Get the latest Ficl release at https://sourceforge.net/projects/ficl/
**
** I am interested in hearing from anyone who uses ficl. If you have
** a problem, a success story, a bug or bugfix, a suggestion, or
** if you would like to contribute to Ficl, please contact me on sourceforge.
**
** L I C E N S E  and  D I S C L A I M E R
**
** Copyright (c) 1997-2026 John W Sadler
** All rights reserved.
** Redistribution and use in source and binary forms, with or without
** modification, are permitted provided that the following conditions
** are met:
** 1. Redistributions of source code must retain the above copyright
**    notice, this list of conditions and the following disclaimer.
** 2. Redistributions in binary form must reproduce the above copyright
**    notice, this list of conditions and the following disclaimer in the
**    documentation and/or other materials provided with the distribution.
** 3. Neither the name of the copyright holder nor the names of its contributors
**    may be used to endorse or promote products derived from this software
**    without specific prior written permission.
**
** THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS ``AS IS''
** AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
** IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
** ARE DISCLAIMED.  IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
** FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
** DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
** OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
** HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
** LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
** OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
** SUCH DAMAGE.
*/

#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#if defined(_WIN32)
    #include <windows.h>
#else
    #include <sys/time.h>
#endif
#include <sys/types.h>
#include <sys/stat.h>
#if defined(_WIN32)
#include <direct.h>
#define getcwd _getcwd
#define chdir  _chdir
#else
#include <unistd.h>
#endif

/* Line editing support - platform-specific includes */
#if defined(_WIN32)
    #include <conio.h>
    #include <windows.h>
#else
    #include <termios.h>
    #include <sys/ioctl.h>
    #include <signal.h>
#endif

#include "ficl.h"

/*
** Unit test extensions based on Unity from ThrowTheSwitch.org
*/
#if !defined FICL_UNIT_TEST
    #define FICL_UNIT_TEST 1
#endif

#if FICL_UNIT_TEST
    #include "dpmath.h"
    #include "unity.h"
#endif

/*
** Line editing constants and data structures
*/
#define MAX_HISTORY 1000
#define INITIAL_LINE_SIZE 256
#define HISTORY_FILE ".ficl_history"

/* Absolute path to history file, set at startup */
static char history_file_path[4096] = "";

/* Key codes for special keys */
#define KEY_NULL 0
#define KEY_CTRL_C 3
#define KEY_CTRL_D 4
#define KEY_BACKSPACE 127
#define KEY_ENTER 13
#define KEY_ESC 27
#define KEY_UP 1000
#define KEY_DOWN 1001
#define KEY_LEFT 1002
#define KEY_RIGHT 1003
#define KEY_HOME 1004
#define KEY_END 1005

/* History management */
static char *history[MAX_HISTORY];
static int history_count = 0;

/* Terminal state */
#if defined(_WIN32)
static DWORD orig_console_mode = 0;
static HANDLE h_stdin = NULL;
static HANDLE h_stdout = NULL;
#else
static struct termios orig_termios;
static int raw_mode_enabled = 0;
#endif

/*
** Interrupt support: SIGINT handler calls vmSigint() to break
** out of the inner loop without polling.
*/
#if !defined(_WIN32)
static FICL_VM *g_activeVM = NULL;

static void handleSIGINT(int sig)
{
    (void)sig;
    if (g_activeVM && g_activeVM->pState)
        vmSigint(g_activeVM);
}

static void enableISIG(FICL_VM *pVM)
{
    g_activeVM = pVM;
    if (raw_mode_enabled)
    {
        struct termios t;
        tcgetattr(STDIN_FILENO, &t);
        t.c_lflag |= ISIG;
        tcsetattr(STDIN_FILENO, TCSANOW, &t);
    }
}

static void disableISIG(void)
{
    g_activeVM = NULL;
    if (raw_mode_enabled)
    {
        struct termios t;
        tcgetattr(STDIN_FILENO, &t);
        t.c_lflag &= ~ISIG;
        tcsetattr(STDIN_FILENO, TCSANOW, &t);
    }
}
#else
    #define enableISIG(pVM) ((void)(pVM))
    #define disableISIG() ((void)0)
#endif

/*
** ======================================================================
** Line Editing Support
** ======================================================================
*/

#if defined(_WIN32)

/* Windows terminal control */
static void enableRawMode(void)
{
    if (h_stdin == NULL) {
        h_stdin = GetStdHandle(STD_INPUT_HANDLE);
        h_stdout = GetStdHandle(STD_OUTPUT_HANDLE);
    }

    if (GetConsoleMode(h_stdin, &orig_console_mode)) {
        DWORD mode = orig_console_mode;
        mode &= ~(ENABLE_ECHO_INPUT | ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT);
        SetConsoleMode(h_stdin, mode);
    }
}

static void disableRawMode(void)
{
    if (h_stdin && orig_console_mode) {
        SetConsoleMode(h_stdin, orig_console_mode);
    }
}

static int readKey(void)
{
    INPUT_RECORD rec;
    DWORD count;

    while (1) {
        if (!ReadConsoleInput(h_stdin, &rec, 1, &count) || count == 0) {
            return KEY_NULL;
        }

        if (rec.EventType == KEY_EVENT && rec.Event.KeyEvent.bKeyDown) {
            KEY_EVENT_RECORD *key = &rec.Event.KeyEvent;

            /* Handle special keys */
            switch (key->wVirtualKeyCode) {
                case VK_LEFT: return KEY_LEFT;
                case VK_RIGHT: return KEY_RIGHT;
                case VK_UP: return KEY_UP;
                case VK_DOWN: return KEY_DOWN;
                case VK_HOME: return KEY_HOME;
                case VK_END: return KEY_END;
                case VK_BACK: return KEY_BACKSPACE;
                case VK_RETURN: return KEY_ENTER;
                default:
                    /* Return ASCII character if printable */
                    if (key->uChar.AsciiChar) {
                        return key->uChar.AsciiChar;
                    }
            }
        }
    }
}

#else

/* Unix/macOS terminal control using termios */
static void enableRawMode(void)
{
    struct termios raw;

    if (!isatty(STDIN_FILENO)) {
        return;  /* Not a terminal */
    }

    if (tcgetattr(STDIN_FILENO, &orig_termios) == -1) {
        return;
    }

    raw = orig_termios;
    raw.c_lflag &= ~(ECHO | ICANON | ISIG);  /* Disable echo, canonical mode, and signals */
    raw.c_cc[VMIN] = 1;   /* Read at least 1 character */
    raw.c_cc[VTIME] = 0;  /* No timeout */

    /* Use TCSADRAIN to preserve any pending input when entering raw mode */
    if (tcsetattr(STDIN_FILENO, TCSADRAIN, &raw) == -1) {
        return;
    }

    raw_mode_enabled = 1;
}

static void disableRawMode(void)
{
    if (raw_mode_enabled) {
        /* Use TCSADRAIN instead of TCSAFLUSH to preserve pending input (for paste) */
        tcsetattr(STDIN_FILENO, TCSADRAIN, &orig_termios);
        raw_mode_enabled = 0;
    }
}

static int readKey(void)
{
    int nread;
    char c;
    char seq[3];

    nread = read(STDIN_FILENO, &c, 1);
    if (nread != 1) {
        return KEY_NULL;
    }

    /* Handle escape sequences */
    if (c == KEY_ESC) {
        /* Read the next two bytes for escape sequences */
        if (read(STDIN_FILENO, &seq[0], 1) != 1) return KEY_ESC;
        if (read(STDIN_FILENO, &seq[1], 1) != 1) return KEY_ESC;

        if (seq[0] == '[') {
            switch (seq[1]) {
                case 'A': return KEY_UP;
                case 'B': return KEY_DOWN;
                case 'C': return KEY_RIGHT;
                case 'D': return KEY_LEFT;
                case 'H': return KEY_HOME;
                case 'F': return KEY_END;
                case '1':
                case '4':
                    /* Home (ESC[1~) or End (ESC[4~) - read the ~ */
                    if (read(STDIN_FILENO, &seq[2], 1) == 1 && seq[2] == '~') {
                        return (seq[1] == '1') ? KEY_HOME : KEY_END;
                    }
                    break;
            }
        }
        return KEY_ESC;
    }

    /* Handle backspace (could be 127 or 8) */
    if (c == 127 || c == 8) {
        return KEY_BACKSPACE;
    }

    /* Handle Ctrl+C and Ctrl+D */
    if (c == KEY_CTRL_C || c == KEY_CTRL_D) {
        return c;
    }

    /* Handle Enter (could be \r or \n) */
    if (c == '\r' || c == '\n') {
        return KEY_ENTER;
    }

    return (unsigned char)c;
}

#endif

/*
** Get the terminal width in columns
*/
static int getTerminalWidth(void)
{
#if defined(_WIN32)
    CONSOLE_SCREEN_BUFFER_INFO csbi;
    if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &csbi)) {
        return csbi.dwSize.X;
    }
#else
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) {
        return ws.ws_col;
    }
#endif
    return 80;  /* default fallback */
}

/*
** Refresh the current line on screen
** Uses horizontal scrolling when the line exceeds the terminal width
** Cursor positioning: prompt + cursor position
*/
static void refreshLine(const char *prompt, const char *buf, int len, int cursor)
{
    int plen = strlen(prompt);
    int cols = getTerminalWidth();
    int available = cols - plen;  /* space for buffer text after prompt */
    int scroll_offset = 0;
    int visible_len;
    int cursor_col;

    if (available < 1) available = 1;

    /* Calculate scroll offset to keep cursor visible */
    if (cursor >= available) {
        scroll_offset = cursor - available + 1;
    }

    visible_len = len - scroll_offset;
    if (visible_len > available) {
        visible_len = available;
    }
    if (visible_len < 0) visible_len = 0;

    cursor_col = plen + (cursor - scroll_offset);

#if defined(_WIN32)
    CONSOLE_SCREEN_BUFFER_INFO csbi;
    COORD coord;

    if (GetConsoleScreenBufferInfo(h_stdout, &csbi)) {
        coord.X = 0;
        coord.Y = csbi.dwCursorPosition.Y;
        SetConsoleCursorPosition(h_stdout, coord);

        DWORD written;
        FillConsoleOutputCharacter(h_stdout, ' ', csbi.dwSize.X, coord, &written);

        printf("%s%.*s", prompt, visible_len, buf + scroll_offset);

        coord.X = cursor_col;
        SetConsoleCursorPosition(h_stdout, coord);
        fflush(stdout);
    }
#else
    /* Move cursor to start of line and clear line */
    write(STDOUT_FILENO, "\r\x1b[K", 4);

    /* Write prompt */
    if (plen > 0) {
        write(STDOUT_FILENO, prompt, plen);
    }

    /* Write visible portion of buffer */
    if (visible_len > 0) {
        write(STDOUT_FILENO, buf + scroll_offset, visible_len);
    }

    /* Move cursor to correct position */
    {
        char cursorSeq[16];
        int seqLen = snprintf(cursorSeq, sizeof(cursorSeq), "\x1b[%dG", cursor_col + 1);
        write(STDOUT_FILENO, cursorSeq, seqLen);
    }
#endif
}

/*
** History management functions
*/
static void addHistory(const char *line)
{
    char *copy;

    if (!line || line[0] == '\0') {
        return;  /* Don't add empty lines */
    }

    /* Don't add if it's the same as the last entry */
    if (history_count > 0 && strcmp(history[history_count - 1], line) == 0) {
        return;
    }

    copy = strdup(line);
    if (!copy) {
        return;
    }

    if (history_count < MAX_HISTORY) {
        history[history_count++] = copy;
    } else {
        /* History full - remove oldest entry */
        free(history[0]);
        memmove(history, history + 1, sizeof(char *) * (MAX_HISTORY - 1));
        history[MAX_HISTORY - 1] = copy;
    }
}

static void loadHistory(void)
{
    FILE *fp;
    char buf[4096];

    fp = fopen(history_file_path, "r");
    if (!fp) {
        return;  /* File doesn't exist yet, that's OK */
    }

    while (fgets(buf, sizeof(buf), fp)) {
        int len = strlen(buf);
        if (len > 0 && buf[len - 1] == '\n') {
            buf[len - 1] = '\0';  /* Remove newline */
        }
        addHistory(buf);
    }

    fclose(fp);
}

static void saveHistoryLine(const char *line)
{
    FILE *fp;

    if (!line || line[0] == '\0') {
        return;
    }

    fp = fopen(history_file_path, "a");
    if (fp) {
        fputs(line, fp);
        fputc('\n', fp);
        fclose(fp);
    }
}

/*
** Initialize the absolute path to the history file.
** Places history in the user's home directory (~/.ficl_history).
*/
static void initHistoryPath(void)
{
    const char *home;

    home = getenv("HOME");
    if (!home)
        home = getenv("USERPROFILE");  /* Windows fallback */

    if (home && strlen(home) + 1 + strlen(HISTORY_FILE) + 1 <= sizeof(history_file_path)) {
        snprintf(history_file_path, sizeof(history_file_path), "%s/%s", home, HISTORY_FILE);
    } else {
        strncpy(history_file_path, HISTORY_FILE, sizeof(history_file_path) - 1);
        history_file_path[sizeof(history_file_path) - 1] = '\0';
    }
}

/*
** Check if there's input available without blocking (for paste detection)
*/
static int inputAvailable(void)
{
#if defined(_WIN32)
    DWORD numEvents = 0;
    if (GetNumberOfConsoleInputEvents(GetStdHandle(STD_INPUT_HANDLE), &numEvents)) {
        return numEvents > 1;  /* More than just our current read */
    }
    return 0;
#else
    /* Use select() with zero timeout to check for pending input */
    struct timeval tv;
    fd_set readfds;

    tv.tv_sec = 0;
    tv.tv_usec = 0;

    FD_ZERO(&readfds);
    FD_SET(STDIN_FILENO, &readfds);

    return select(STDIN_FILENO + 1, &readfds, NULL, NULL, &tv) > 0;
#endif
}

/*
** Simple line reading fallback for non-TTY input (pipes, redirects, pastes)
*/
static char* readLineSimple(const char *prompt)
{
    char buf[4096];

    printf("%s", prompt);
    fflush(stdout);

    if (fgets(buf, sizeof(buf), stdin) == NULL) {
        return NULL;
    }

    /* Remove newline if present */
    int len = strlen(buf);
    if (len > 0 && buf[len - 1] == '\n') {
        buf[len - 1] = '\0';
    }

    return strdup(buf);
}

/*
** Main line editing function
** Returns a malloc'd string or NULL on EOF
*/
static char* editLine(const char *prompt)
{
    char *buf;
    int buf_capacity = INITIAL_LINE_SIZE;
    int buf_len = 0;
    int cursor = 0;
    int history_index = history_count;
    char *saved_line = NULL;  /* Save current line when navigating history */

#if defined(_WIN32)
    /* Check if stdin is a console on Windows */
    DWORD mode;
    if (!GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &mode)) {
        return readLineSimple(prompt);  /* Not a console */
    }
#else
    /* Check if stdin is a TTY on Unix/macOS */
    if (!isatty(STDIN_FILENO)) {
        return readLineSimple(prompt);  /* Not a TTY */
    }
#endif

    /* Enable raw mode for the terminal */
    enableRawMode();

    /* Allocate initial buffer */
    buf = (char *)malloc(buf_capacity);
    if (!buf) {
        return NULL;
    }
    buf[0] = '\0';

    /* Start on a new line to avoid clearing previous output */
    printf("\n");

    /* Print initial prompt */
    printf("%s", prompt);
    fflush(stdout);

    while (1) {
        int key = readKey();

        if (key == KEY_NULL) {
            free(buf);
            if (saved_line) free(saved_line);
            disableRawMode();
            return NULL;
        }

        if (key == KEY_CTRL_C || key == KEY_CTRL_D) {
            /* Exit */
            printf("\n");
            free(buf);
            if (saved_line) free(saved_line);
            disableRawMode();
            return NULL;
        }

        if (key == KEY_ENTER) {
            /* Submit line */
            printf("\n");
            if (saved_line) free(saved_line);
            /* Disable raw mode before returning so inputAvailable() works correctly */
            disableRawMode();
            return buf;
        }

        if (key == KEY_BACKSPACE) {
            /* Delete character before cursor */
            if (cursor > 0) {
                memmove(buf + cursor - 1, buf + cursor, buf_len - cursor + 1);
                cursor--;
                buf_len--;
                refreshLine(prompt, buf, buf_len, cursor);
            }
            continue;
        }

        if (key == KEY_LEFT) {
            /* Move cursor left */
            if (cursor > 0) {
                cursor--;
                refreshLine(prompt, buf, buf_len, cursor);
            }
            continue;
        }

        if (key == KEY_RIGHT) {
            /* Move cursor right */
            if (cursor < buf_len) {
                cursor++;
                refreshLine(prompt, buf, buf_len, cursor);
            }
            continue;
        }

        if (key == KEY_HOME) {
            /* Move to start of line */
            cursor = 0;
            refreshLine(prompt, buf, buf_len, cursor);
            continue;
        }

        if (key == KEY_END) {
            /* Move to end of line */
            cursor = buf_len;
            refreshLine(prompt, buf, buf_len, cursor);
            continue;
        }

        if (key == KEY_UP) {
            /* Navigate to previous history entry */
            if (history_index > 0) {
                /* Save current line if at the end of history */
                if (history_index == history_count && !saved_line) {
                    saved_line = strdup(buf);
                }

                history_index--;
                strcpy(buf, history[history_index]);
                buf_len = strlen(buf);
                cursor = buf_len;
                refreshLine(prompt, buf, buf_len, cursor);
            }
            continue;
        }

        if (key == KEY_DOWN) {
            /* Navigate to next history entry */
            if (history_index < history_count) {
                history_index++;
                if (history_index == history_count) {
                    /* Restore saved line */
                    if (saved_line) {
                        strcpy(buf, saved_line);
                        free(saved_line);
                        saved_line = NULL;
                    } else {
                        buf[0] = '\0';
                    }
                } else {
                    strcpy(buf, history[history_index]);
                }
                buf_len = strlen(buf);
                cursor = buf_len;
                refreshLine(prompt, buf, buf_len, cursor);
            }
            continue;
        }

        /* Regular character - insert at cursor */
        if (key >= 32 && key < 127) {
            /* Grow buffer if needed */
            if (buf_len + 1 >= buf_capacity) {
                buf_capacity *= 2;
                char *new_buf = (char *)realloc(buf, buf_capacity);
                if (!new_buf) {
                    free(buf);
                    if (saved_line) free(saved_line);
                    return NULL;
                }
                buf = new_buf;
            }

            /* Insert character */
            memmove(buf + cursor + 1, buf + cursor, buf_len - cursor + 1);
            buf[cursor] = (char)key;
            cursor++;
            buf_len++;
            refreshLine(prompt, buf, buf_len, cursor);
        }
    }
}

/*
** ======================================================================
** End of Line Editing Support
** ======================================================================
*/

/*
** Ficl interface to POSIX getcwd()
** Prints the current working directory using the VM's
** textOut method...
*/
static void ficlGetCWD(FICL_VM *pVM)
{
    char *cp;

    cp = getcwd(NULL, 80);
    vmTextOut(pVM, cp, true);
    free(cp);
    return;
}

/*
** Ficl interface to chdir
** Gets a newline (or NULL) delimited string from the input
** and feeds it to the Posix chdir function...
** Example:
**    cd c:\tmp
*/
static void ficlChDir(FICL_VM *pVM)
{
    FICL_STRING *pFS = (FICL_STRING *)pVM->scratch;
    vmGetString(pVM, pFS, '\n');
    if (pFS->count > 0)
    {
        int err = chdir(pFS->text);
        if (err)
        {
            vmTextOut(pVM, "Error: path not found ", false);
            vmTextOut(pVM, pFS->text, true);
            vmThrow(pVM, VM_ERREXIT);
        }
    }
    else
    {
        vmTextOut(pVM, "Warning (chdir): nothing happened", true);
    }
    return;
}

/*
** Ficl interface to system (ANSI)
** Gets a newline (or NULL) delimited string from the input
** and feeds it to the Posix system function...
** Example:
**    system ls -l
*/
static void ficlSystem(FICL_VM *pVM)
{
    FICL_STRING *pFS = (FICL_STRING *)pVM->scratch;

    vmGetString(pVM, pFS, '\n');
    if (pFS->count > 0)
    {
        int err = system(pFS->text);
        if (err)
        {
            snprintf(pVM->scratch, sizeof(pVM->scratch), "System call returned %d", err);
            vmTextOut(pVM, pVM->scratch, true);
            vmThrow(pVM, VM_QUIT);
        }
    }
    else
    {
        vmTextOut(pVM, "Warning (system): nothing happened", true);
    }
    return;
}

/*
** Load a text file and execute it
** Line oriented... filename is newline (or NULL) delimited.
** Example:
**    load test.ficl
*/
#define nLINEBUF 256
static void ficlLoad(FICL_VM *pVM)
{
    char    cp[nLINEBUF];
    char    filename[nLINEBUF];
    FICL_STRING *pFilename = (FICL_STRING *)filename;
    int     nLine = 0;
    FILE   *fp;
    int     result;
    CELL    id;
    struct stat buf;

    vmGetString(pVM, pFilename, '\n');

    if (pFilename->count <= 0)
    {
        vmTextOut(pVM, "Warning (load): empty filename", true);
        return;
    }

    /*
    ** get the file's size and make sure it exists
    */
    result = stat( pFilename->text, &buf );

    if (result != 0)
    {
        vmTextOut(pVM, "Unable to stat file: ", false);
        vmTextOut(pVM, pFilename->text, true);
        vmThrow(pVM, VM_ERREXIT);
    }

    fp = fopen(pFilename->text, "r");
    if (!fp)
    {
        vmTextOut(pVM, "Unable to open file ", false);
        vmTextOut(pVM, pFilename->text, true);
        vmThrow(pVM, VM_ERREXIT);
    }

    vmTextOut(pVM, "loading ", false);
    vmTextOut(pVM, pFilename->text, true);

    /* save any prior file in process*/
    id = pVM->sourceID;
    pVM->sourceID.p = (void *)fp;

    /* feed each line to ficlExec */
    assert(fp != NULL);  /* vmThrow above ensures we never reach here with fp == NULL */
    while (fgets(cp, nLINEBUF, fp))
    {
        int len = strlen(cp) - 1;

        nLine++;
        if (len <= 0)
            continue;

        if (cp[len] == '\n')
            cp[len] = '\0';

        result = ficlExec(pVM, cp);
        /* handle "bye" in loaded files. --lch */
        switch (result)
        {
            case VM_OUTOFTEXT:
            case VM_USEREXIT:
                break;

            default:
                pVM->sourceID = id;
                fclose(fp);
                vmThrowErr(pVM, "Error loading file <%s> line %d", pFilename->text, nLine);
                break;
        }
    }
    /*
    ** Pass an empty line with SOURCE-ID == -1 to flush
    ** any pending REFILLs (as required by FILE wordset)
    */
    pVM->sourceID.i = -1;
    ficlExec(pVM, "");

    pVM->sourceID = id;
    fclose(fp);

    /* handle "bye" in loaded files. --lch */
    if (result == VM_USEREXIT)
        vmThrow(pVM, VM_USEREXIT);
    return;
}

/*
** Dump a tab delimited file that summarizes the contents of the
** dictionary hash table by hashcode...
*/
static void spewHash(FICL_VM *pVM)
{
    FICL_HASH *pHash = vmGetDict(pVM)->pForthWords;
    FICL_WORD *pFW;
    FILE *pOut;
    unsigned i;
    unsigned nHash = pHash->size;

    if (!vmGetWordToScr(pVM))
        vmThrow(pVM, VM_OUTOFTEXT);

    pOut = fopen(pVM->scratch, "w");
    if (!pOut)
    {
        vmTextOut(pVM, "unable to open file", true);
        return;
    }

    /* header line */
    if (fputs("Row\tnEntries\tNames\n", pOut) < 0) {
        fclose(pOut);
        return;
    }

    for (i=0; i < nHash; i++)
    {
        int n = 0;
        char buf[512];
        int len;

        pFW = pHash->table[i];
        while (pFW)
        {
            n++;
            pFW = pFW->link;
        }

        len = snprintf(buf, sizeof(buf), "%d\t%d", i, n);
        if (len < 0 || len >= (int)sizeof(buf) || fputs(buf, pOut) < 0)
        {
            fclose(pOut);
            return;
        }

        pFW = pHash->table[i];
        while (pFW)
        {
            len = snprintf(buf, sizeof(buf), "\t%.32s", pFW->name);
            if (len < 0 || len >= (int)sizeof(buf) || fputs(buf, pOut) < 0)
            {
                fclose(pOut);
                return;
            }
            pFW = pFW->link;
        }

        if (fputc('\n', pOut) < 0)
        {
            fclose(pOut);
            return;
        }
    }

    fclose(pOut);
    return;
}

static void ficlBreak(FICL_VM *pVM)
{
    pVM->state = pVM->state; /* no-op for the debugger to grab - set a breakpoint here */
    return;
}

static void ficlClock(FICL_VM *pVM)
{
    FICL_UNS now;
#if defined(_WIN32)
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    now = (FICL_UNS)counter.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    now = (FICL_UNS)ts.tv_sec * 1000000000u + (FICL_UNS)ts.tv_nsec;
#endif
    stackPushUNS(pVM->pStack, now);
    return;
}

static void clocksPerSec(FICL_VM *pVM)
{
#if defined(_WIN32)
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    stackPushUNS(pVM->pStack, (FICL_UNS)freq.QuadPart);
#else
    stackPushUNS(pVM->pStack, 1000000000u);
#endif
    return;
}

/*
**             t e s t - e r r o r
** Test error reporting callback for scripted tests (see test/tester.fr)
*/
static int nTestFails = 0;
static void testError(FICL_VM *pVM)
{
    FICL_IGNORE(pVM);
    nTestFails++;
    return;
}

static void nTestErrors(FICL_VM *pVM)
{
    stackPushINT(pVM->pStack, nTestFails);
    return;
}


void buildTestInterface(FICL_SYSTEM *pSys)
{
    ficlBuild(pSys, "break",    ficlBreak,    FW_DEFAULT);
    ficlBuild(pSys, "clock",    ficlClock,    FW_DEFAULT);
    ficlBuild(pSys, "cd",       ficlChDir,    FW_DEFAULT);
    ficlBuild(pSys, "load",     ficlLoad,     FW_DEFAULT);
    ficlBuild(pSys, "pwd",      ficlGetCWD,   FW_DEFAULT);
    ficlBuild(pSys, "system",   ficlSystem,   FW_DEFAULT);
    ficlBuild(pSys, "spewhash", spewHash,     FW_DEFAULT);
    ficlBuild(pSys, "test-error", testError,  FW_DEFAULT); /* ficltest.fr signaling */
    ficlBuild(pSys, "#errors",  nTestErrors,  FW_DEFAULT);
    ficlBuild(pSys, "clocks/sec",
                                clocksPerSec, FW_DEFAULT);

    return;
}

#if FICL_UNIT_TEST
    void setUp(void)
    {
    }

    void tearDown(void)
    {
    }

    static void dummyCode(FICL_VM *pVM)
    {
        (void)pVM;
    }

    static void wordLayoutTest(void)
    {
        TEST_ASSERT_TRUE((FICL_WORD_HEADER_BYTES % sizeof(CELL)) == 0);
        TEST_ASSERT_TRUE(FICL_WORD_BASE_BYTES == FICL_WORD_HEADER_BYTES + sizeof(CELL));
        TEST_ASSERT_TRUE(FICL_WORD_BASE_CELLS == (FICL_WORD_BASE_BYTES / sizeof(CELL)));
    }

    static void wordAppendBodyTest(void)
    {
        FICL_DICT *dp = dictCreate(256);
        STRINGINFO si;
        FICL_WORD *pFW;
        const char *name = "testword";

        SI_SETLEN(si, strlen(name));
        SI_SETPTR(si, name);
        pFW = dictAppendWord2(dp, si, dummyCode, FW_DEFAULT);

        TEST_ASSERT_TRUE(pFW != NULL);
        TEST_ASSERT_TRUE(pFW->param == dp->here);
        TEST_ASSERT_TRUE(pFW->nName == (FICL_COUNT)strlen(name));
        {
            CELL *body = pFW->param + 1;
            FICL_WORD *from = (FICL_WORD *)((char *)body - FICL_WORD_BASE_BYTES);
            TEST_ASSERT_TRUE(from == pFW);
        }

        dictDelete(dp);
    }

    static void hashLayoutTest(void)
    {
        size_t base = offsetof(FICL_HASH, table);
        TEST_ASSERT_TRUE((base % sizeof(void *)) == 0);
        TEST_ASSERT_TRUE(FICL_HASH_BYTES(1) == base + sizeof(FICL_WORD *));
        TEST_ASSERT_TRUE(FICL_HASH_BYTES(4) == base + 4 * sizeof(FICL_WORD *));
    }

    static void hashCreateTest(void)
    {
        FICL_DICT *dp = dictCreateHashed(256, 7);
        FICL_HASH *pHash = dp->pForthWords;
        unsigned i;

        TEST_ASSERT_TRUE(pHash != NULL);
        TEST_ASSERT_TRUE(pHash->size == 7);
        for (i = 0; i < pHash->size; ++i)
        {
            TEST_ASSERT_TRUE(pHash->table[i] == NULL);
        }

        dictDelete(dp);
    }

    static void hashLookupSizesTest(void)
    {
        static const unsigned sizes[] = { 1, 2, 3, 4, 7, 13, 64, 251, 256 };
        static const char * const names[] = {
            "Alpha", "beta", "GAMMA_1", "delta-2",
            "foo@bar", "foo[bar]", "a/mod", "2swap"
        };
        static const char * const queries[] = {
            "alpha", "BETA", "gamma_1", "DELTA-2",
            "FOO@BAR", "FOO[BAR]", "A/MOD", "2SWAP"
        };
        size_t s;
        size_t n;

        /* ASCII case-folding boundary checks: '@' vs '`', '[' vs '{' must not fold */
        {
            STRINGINFO s1, s2;
            SI_PSZ(s1, "FooBar");
            SI_PSZ(s2, "foobar");
            TEST_ASSERT_EQUAL_UINT16(hashHashCode(s1), hashHashCode(s2));
            SI_PSZ(s2, "FOOBAR");
            TEST_ASSERT_EQUAL_UINT16(hashHashCode(s1), hashHashCode(s2));

            TEST_ASSERT_EQUAL_INT(0, strincmp("AbC-09", "aBc-09", 6));
            TEST_ASSERT_TRUE(strincmp("@", "`", 1) != 0);
            TEST_ASSERT_TRUE(strincmp("[", "{", 1) != 0);
            TEST_ASSERT_TRUE(strincmp("abc", "abd", 3) < 0);
            TEST_ASSERT_TRUE(strincmp("abd", "abc", 3) > 0);
        }

        for (s = 0; s < sizeof(sizes) / sizeof(sizes[0]); ++s)
        {
            FICL_DICT *dp = dictCreateHashed(1024, sizes[s]);
            FICL_WORD *inserted[sizeof(names) / sizeof(names[0])];

            for (n = 0; n < sizeof(names) / sizeof(names[0]); ++n)
            {
                inserted[n] = dictAppendWord(dp, names[n], dummyCode, FW_DEFAULT);
                TEST_ASSERT_TRUE(inserted[n] != NULL);
            }

            for (n = 0; n < sizeof(names) / sizeof(names[0]); ++n)
            {
                STRINGINFO si;
                FICL_WORD *found;
                SI_PSZ(si, queries[n]);
                found = dictLookup(dp, si);
                TEST_ASSERT_TRUE(found == inserted[n]);
            }

            /* Non-matching lookup (including non-alpha ASCII boundary traps) */
            {
                STRINGINFO miss;
                SI_PSZ(miss, "foo`bar");
                TEST_ASSERT_TRUE(dictLookup(dp, miss) == NULL);
                SI_PSZ(miss, "foo{bar]");
                TEST_ASSERT_TRUE(dictLookup(dp, miss) == NULL);
                SI_PSZ(miss, "missing-word");
                TEST_ASSERT_TRUE(dictLookup(dp, miss) == NULL);
            }

            dictDelete(dp);
        }
    }

    static void hashZeroBucketsTest(void)
    {
        /* C API clamping: dictCreateHashed, dictEmpty, dictCreateWordlist */
        {
            FICL_DICT *dp = dictCreateHashed(16, 0);
            FICL_WORD *w;
            FICL_HASH *wl;
            STRINGINFO si;

            TEST_ASSERT_TRUE(dp != NULL);
            TEST_ASSERT_EQUAL_UINT(1u, dp->pForthWords->size);

            w = dictAppendWord(dp, "alpha", dummyCode, FW_DEFAULT);
            TEST_ASSERT_TRUE(w != NULL);
            SI_PSZ(si, "ALPHA");
            TEST_ASSERT_TRUE(dictLookup(dp, si) == w);

            dictEmpty(dp, 0);
            TEST_ASSERT_EQUAL_UINT(1u, dp->pForthWords->size);
            w = dictAppendWord(dp, "beta", dummyCode, FW_DEFAULT);
            TEST_ASSERT_TRUE(w != NULL);
            SI_PSZ(si, "beta");
            TEST_ASSERT_TRUE(dictLookup(dp, si) == w);

            wl = dictCreateWordlist(dp, 0);
            TEST_ASSERT_TRUE(wl != NULL);
            TEST_ASSERT_EQUAL_UINT(1u, wl->size);

            wl = dictCreateWordlist(dp, -5);
            TEST_ASSERT_TRUE(wl != NULL);
            TEST_ASSERT_EQUAL_UINT(1u, wl->size);

            dictDelete(dp);
        }

        /* Direct zero-size FICL_HASH guard (no OOB access even under -DNDEBUG) */
        {
            FICL_HASH *zeroHash = (FICL_HASH *)ficlMalloc(FICL_HASH_BYTES(0));
            FICL_WORD dummyWord;
            STRINGINFO si;

            TEST_ASSERT_TRUE(zeroHash != NULL);
            zeroHash->link = NULL;
            zeroHash->name = NULL;
            zeroHash->size = 0;

            memset(&dummyWord, 0, sizeof(dummyWord));
            dummyWord.hash = 0x1234;
            hashInsertWord(zeroHash, &dummyWord);

            SI_PSZ(si, "alpha");
            TEST_ASSERT_TRUE(hashLookup(zeroHash, si, hashHashCode(si)) == NULL);

            ficlFree(zeroHash);
        }

        /* Forth 0 ficl-wordlist and -1 ficl-wordlist regression test */
        {
            FICL_SYSTEM *pSys = ficlInitSystem(20000);
            FICL_VM *pVM = ficlNewVM(pSys);
            int ret;

            ret = ficlEvaluate(pVM,
                "0 ficl-wordlist dup >search set-current "
                ": zero-wl-word 123 ; "
                "zero-wl-word");
            TEST_ASSERT_EQUAL_INT(VM_OUTOFTEXT, ret);
            TEST_ASSERT_EQUAL_INT64(123, stackPopINT(pVM->pStack));

            ret = ficlEvaluate(pVM,
                "-1 ficl-wordlist dup >search set-current "
                ": neg-wl-word 456 ; "
                "neg-wl-word");
            TEST_ASSERT_EQUAL_INT(VM_OUTOFTEXT, ret);
            TEST_ASSERT_EQUAL_INT64(456, stackPopINT(pVM->pStack));

            ficlTermSystem(pSys);
        }
    }

    static void vmDivModEdgeTest(void)
    {
        FICL_SYSTEM *pSys = ficlInitSystem(20000);
        FICL_VM *pVM = ficlNewVM(pSys);
        int ret;

        /* Compiled colon words exercise vmInnerLoop; direct words exercise vmExecute */
        ret = ficlEvaluate(pVM,
            ": c-mod mod ; : c-/mod /mod ; : c-/ / ; : c-*/ */ ; : c-*/mod */mod ;");
        TEST_ASSERT_EQUAL_INT(VM_OUTOFTEXT, ret);

        /* Symmetric division across all four sign quadrants */
        {
            static const struct {
                FICL_INT a;
                FICL_INT b;
                FICL_INT quot;
                FICL_INT rem;
            } cases[] = {
                {  10,   7,  1,  3 },
                { -10,   7, -1, -3 },
                {  10,  -7, -1,  3 },
                { -10,  -7,  1, -3 },
                {   0,   7,  0,  0 },
                {   0,  -7,  0,  0 },
                {  10,  -1, -10, 0 },
                { -10,  -1,  10, 0 },
                {   0,  -1,   0, 0 },
                {  10,   0,  -1, 10 },
                { -10,   0,   1, -10 },
                {   0,   0,  -1,  0 },
                { INTPTR_MAX,  0, -1, INTPTR_MAX },
                { INTPTR_MIN,  0,  1, INTPTR_MIN },
                { INTPTR_MAX,  1, INTPTR_MAX,  0 },
                { INTPTR_MAX, -1, -INTPTR_MAX, 0 },
                { INTPTR_MAX,  2, INTPTR_MAX / 2, 1 },
                { INTPTR_MAX, -2, -(INTPTR_MAX / 2), 1 },
                { INTPTR_MIN,  1, INTPTR_MIN,  0 },
                { INTPTR_MIN, -1, INTPTR_MIN,  0 },
                { INTPTR_MIN,  2, INTPTR_MIN / 2, 0 },
                { INTPTR_MIN, -2, -(INTPTR_MIN / 2), 0 },
                { INTPTR_MIN,  3, INTPTR_MIN / 3, INTPTR_MIN % 3 },
                { INTPTR_MIN, -3, INTPTR_MIN / -3, INTPTR_MIN % -3 },
                { INTPTR_MIN, INTPTR_MIN, 1, 0 },
                { INTPTR_MAX, INTPTR_MAX, 1, 0 },
                { INTPTR_MIN, INTPTR_MAX, -1, -1 }
            };
            size_t k;

            for (k = 0; k < sizeof(cases) / sizeof(cases[0]); ++k)
            {
                /* Compiled MOD */
                stackPushINT(pVM->pStack, cases[k].a);
                stackPushINT(pVM->pStack, cases[k].b);
                ret = ficlEvaluate(pVM, "c-mod");
                TEST_ASSERT_EQUAL_INT(VM_OUTOFTEXT, ret);
                TEST_ASSERT_EQUAL_INT64(cases[k].rem, stackPopINT(pVM->pStack));

                /* Compiled /MOD ( -- rem quot ) */
                stackPushINT(pVM->pStack, cases[k].a);
                stackPushINT(pVM->pStack, cases[k].b);
                ret = ficlEvaluate(pVM, "c-/mod");
                TEST_ASSERT_EQUAL_INT(VM_OUTOFTEXT, ret);
                TEST_ASSERT_EQUAL_INT64(cases[k].quot, stackPopINT(pVM->pStack));
                TEST_ASSERT_EQUAL_INT64(cases[k].rem, stackPopINT(pVM->pStack));

                /* Compiled / */
                stackPushINT(pVM->pStack, cases[k].a);
                stackPushINT(pVM->pStack, cases[k].b);
                ret = ficlEvaluate(pVM, "c-/");
                TEST_ASSERT_EQUAL_INT(VM_OUTOFTEXT, ret);
                TEST_ASSERT_EQUAL_INT64(cases[k].quot, stackPopINT(pVM->pStack));

                /* Interpreted (vmExecute) /MOD and MOD */
                stackPushINT(pVM->pStack, cases[k].a);
                stackPushINT(pVM->pStack, cases[k].b);
                ret = ficlEvaluate(pVM, "/mod");
                TEST_ASSERT_EQUAL_INT(VM_OUTOFTEXT, ret);
                TEST_ASSERT_EQUAL_INT64(cases[k].quot, stackPopINT(pVM->pStack));
                TEST_ASSERT_EQUAL_INT64(cases[k].rem, stackPopINT(pVM->pStack));

                stackPushINT(pVM->pStack, cases[k].a);
                stackPushINT(pVM->pStack, cases[k].b);
                ret = ficlEvaluate(pVM, "mod");
                TEST_ASSERT_EQUAL_INT(VM_OUTOFTEXT, ret);
                TEST_ASSERT_EQUAL_INT64(cases[k].rem, stackPopINT(pVM->pStack));

                stackPushINT(pVM->pStack, cases[k].a);
                stackPushINT(pVM->pStack, cases[k].b);
                ret = ficlEvaluate(pVM, "/");
                TEST_ASSERT_EQUAL_INT(VM_OUTOFTEXT, ret);
                TEST_ASSERT_EQUAL_INT64(cases[k].quot, stackPopINT(pVM->pStack));
            }
        }

        /* Compiled star-slash and star-slash-mod with 128-bit intermediate product */
        stackPushINT(pVM->pStack, INTPTR_MAX);
        stackPushINT(pVM->pStack, 4);
        stackPushINT(pVM->pStack, 4);
        ret = ficlEvaluate(pVM, "c-*/");
        TEST_ASSERT_EQUAL_INT(VM_OUTOFTEXT, ret);
        TEST_ASSERT_EQUAL_INT64(INTPTR_MAX, stackPopINT(pVM->pStack));

        stackPushINT(pVM->pStack, INTPTR_MIN);
        stackPushINT(pVM->pStack, INTPTR_MIN);
        stackPushINT(pVM->pStack, INTPTR_MIN);
        ret = ficlEvaluate(pVM, "c-*/mod");
        TEST_ASSERT_EQUAL_INT(VM_OUTOFTEXT, ret);
        TEST_ASSERT_EQUAL_INT64(INTPTR_MIN, stackPopINT(pVM->pStack));
        TEST_ASSERT_EQUAL_INT64(0, stackPopINT(pVM->pStack));

        /* Divide-by-zero parity for star-slash, star-slash-mod, and um/mod */
        ret = ficlEvaluate(pVM, "10 1 0 c-*/");
        TEST_ASSERT_EQUAL_INT(VM_OUTOFTEXT, ret);
        TEST_ASSERT_EQUAL_INT64(-1, stackPopINT(pVM->pStack));

        ret = ficlEvaluate(pVM, "10 1 0 */");
        TEST_ASSERT_EQUAL_INT(VM_OUTOFTEXT, ret);
        TEST_ASSERT_EQUAL_INT64(-1, stackPopINT(pVM->pStack));

        ret = ficlEvaluate(pVM, "-10 1 0 c-*/mod");
        TEST_ASSERT_EQUAL_INT(VM_OUTOFTEXT, ret);
        TEST_ASSERT_EQUAL_INT64(1, stackPopINT(pVM->pStack));
        TEST_ASSERT_EQUAL_INT64(-10, stackPopINT(pVM->pStack));

        ret = ficlEvaluate(pVM, "42 0 0 um/mod");
        TEST_ASSERT_EQUAL_INT(VM_OUTOFTEXT, ret);
        TEST_ASSERT_EQUAL_UINT64(~(FICL_UNS)0, stackPopUNS(pVM->pStack));
        TEST_ASSERT_EQUAL_UINT64(42, stackPopUNS(pVM->pStack));

        ficlTermSystem(pSys);
    }

#if FICL_ROBUST > 1
    static void vmQuietOut(FICL_VM *pVM, const char *text, bool fNewline)
    {
        FICL_IGNORE(pVM);
        FICL_IGNORE(text);
        FICL_IGNORE(fNewline);
    }

    static void vmStackBoundsTest(void)
    {
        FICL_SYSTEM *pSys = ficlInitSystem(20000);
        FICL_VM *pVM = vmCreate(NULL, 8, 32);
        int ret;

        pVM->pSys = pSys;
        pVM->link = pSys->vmList;
        pSys->vmList = pVM;
        vmSetTextOut(pVM, vmQuietOut);

        ret = ficlEvaluate(pVM,
            ": u-drop drop ; : u-add + ; : u-rot rot ; "
            ": fill-exact 0 do 1 loop ; "
            ": push-one 42 ; : dup-top dup ; : two-dup 2dup ;");
        TEST_ASSERT_EQUAL_INT(VM_OUTOFTEXT, ret);

        /* Underflow checks for pop == 1, pop == 2, pop == 3 */
        ret = ficlEvaluate(pVM, "u-drop");
        TEST_ASSERT_EQUAL_INT(VM_ERREXIT, ret);
        TEST_ASSERT_EQUAL_INT(0, stackDepth(pVM->pStack));

        ret = ficlEvaluate(pVM, "1 u-add");
        TEST_ASSERT_EQUAL_INT(VM_ERREXIT, ret);
        TEST_ASSERT_EQUAL_INT(0, stackDepth(pVM->pStack));

        ret = ficlEvaluate(pVM, "1 2 u-rot");
        TEST_ASSERT_EQUAL_INT(VM_ERREXIT, ret);
        TEST_ASSERT_EQUAL_INT(0, stackDepth(pVM->pStack));

        /* Exact fill to capacity (8 cells) must succeed */
        ret = ficlEvaluate(pVM, "8 fill-exact");
        TEST_ASSERT_EQUAL_INT(VM_OUTOFTEXT, ret);
        TEST_ASSERT_EQUAL_INT(8, stackDepth(pVM->pStack));

        /* Overflow by +1 via LIT and DUP at exact capacity */
        ret = ficlEvaluate(pVM, "push-one");
        TEST_ASSERT_EQUAL_INT(VM_ERREXIT, ret);
        TEST_ASSERT_EQUAL_INT(0, stackDepth(pVM->pStack));

        ret = ficlEvaluate(pVM, "8 fill-exact dup-top");
        TEST_ASSERT_EQUAL_INT(VM_ERREXIT, ret);
        TEST_ASSERT_EQUAL_INT(0, stackDepth(pVM->pStack));

        /* Overflow by +2 via 2DUP when only 1 free cell remains */
        ret = ficlEvaluate(pVM, "7 fill-exact two-dup");
        TEST_ASSERT_EQUAL_INT(VM_ERREXIT, ret);
        TEST_ASSERT_EQUAL_INT(0, stackDepth(pVM->pStack));

        /* Return-stack sync + CATCH recovery on underflow */
        ret = ficlEvaluate(pVM, ": try-catch ['] u-drop catch ; try-catch");
        TEST_ASSERT_EQUAL_INT(VM_OUTOFTEXT, ret);
        TEST_ASSERT_EQUAL_INT(VM_ERREXIT, stackPopINT(pVM->pStack));

        ficlTermSystem(pSys);
    }
#endif /* FICL_ROBUST > 1 */

#if FICL_WANT_INTERRUPT
    /* vmInterruptBeginAgainTest - interrupt a BEGIN AGAIN loop via vmInterrupt */
    static void vmInterruptBeginAgainTest(void)
    {
        FICL_SYSTEM *pSys = ficlInitSystem(20000);
        FICL_VM    *pVM   = ficlNewVM(pSys);
        int ret;

        ficlEvaluate(pVM, ": spin BEGIN AGAIN ;");

        vmInterrupt(pVM);
        ret = ficlEvaluate(pVM, "spin");

        TEST_ASSERT_EQUAL_INT_MESSAGE(VM_INTERRUPT, ret,
            "BEGIN AGAIN loop should return VM_INTERRUPT");
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, pVM->interrupt,
            "interrupt flag should be clear after being noticed");

        ficlTermSystem(pSys);
    }

    /* vmInterruptDoLoopTest - interrupt a DO LOOP via vmInterrupt */
    static void vmInterruptDoLoopTest(void)
    {
        FICL_SYSTEM *pSys = ficlInitSystem(20000);
        FICL_VM    *pVM   = ficlNewVM(pSys);
        int ret;

        ficlEvaluate(pVM, ": spinloop 0 0 DO LOOP ;");

        vmInterrupt(pVM);
        ret = ficlEvaluate(pVM, "spinloop");

        TEST_ASSERT_EQUAL_INT_MESSAGE(VM_INTERRUPT, ret,
            "DO LOOP should return VM_INTERRUPT");
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, pVM->interrupt,
            "interrupt flag should be clear after being noticed");

        ficlTermSystem(pSys);
    }

    /* vmInterruptAckTest - flag is auto-cleared; second call executes normally */
    static void vmInterruptAckTest(void)
    {
        FICL_SYSTEM *pSys = ficlInitSystem(20000);
        FICL_VM    *pVM   = ficlNewVM(pSys);
        int ret;

        ficlEvaluate(pVM, ": spin BEGIN AGAIN ;");
        ficlEvaluate(pVM, ": noop ;");

        vmInterrupt(pVM);
        ficlEvaluate(pVM, "spin");      /* interrupted - flag auto-cleared */

        /* flag is clear; a benign word should complete normally */
        ret = ficlEvaluate(pVM, "noop");
        TEST_ASSERT_EQUAL_INT_MESSAGE(VM_OUTOFTEXT, ret,
            "after auto-clear, subsequent execution should complete normally");

        ficlTermSystem(pSys);
    }
#endif /* FICL_WANT_INTERRUPT */

    /*
    ** Debugger breakpoint tests. Each session feeds one line at a time to
    ** ficlExec, as a user at the console would, and captures the output.
    */
    static char   dbgOut[8192];
    static size_t dbgLen;

    /* dbgCapture - OUTFUNC that appends text to dbgOut */
    static void dbgCapture(FICL_VM *pVM, const char *text, bool fNewline)
    {
        size_t room;
        size_t n = strlen(text);

        (void)pVM;
        if (dbgLen + 2 > sizeof(dbgOut))
            return;
        room = sizeof(dbgOut) - dbgLen - 2;
        if (n > room)
            n = room;
        memcpy(dbgOut + dbgLen, text, n);
        dbgLen += n;
        if (fNewline)
            dbgOut[dbgLen++] = '\n';
        dbgOut[dbgLen] = '\0';
    }

    /* dbgNewVM - create a system and a VM whose output goes to dbgOut */
    static FICL_VM *dbgNewVM(FICL_SYSTEM **ppSys)
    {
        FICL_VM *pVM;

        *ppSys = ficlInitSystem(20000);
        pVM = ficlNewVM(*ppSys);
        vmSetTextOut(pVM, dbgCapture);
        dbgLen = 0;
        dbgOut[0] = '\0';
        return pVM;
    }

    /* dbgScript - feed each newline-separated line to ficlExec; return the last result */
    static int dbgScript(FICL_VM *pVM, const char *script)
    {
        int ret = VM_OUTOFTEXT;

        while (*script)
        {
            const char *eol = strchr(script, '\n');
            size_t len = eol ? (size_t)(eol - script) : strlen(script);

            ret = ficlExecC(pVM, script, (FICL_INT)len);
            script += len;
            if (*script == '\n')
                script++;
        }

        return ret;
    }

    /* dbgIsArmed - true if pc holds the break opcode for slot */
    static bool dbgIsArmed(CELL *pc, int slot)
    {
        return pc->u == BC_MAKE(FICL_OP_STEP_BREAK, slot);
    }

    /* dbgSessionOver - assert no session is active and no breakpoint remains */
    static void dbgSessionOver(FICL_SYSTEM *pSys)
    {
        int i;

        TEST_ASSERT_TRUE_MESSAGE(pSys->pDebugVM == NULL, "session should have ended");
        for (i = 0; i < pSys->nBP; i++)
        {
            TEST_ASSERT_TRUE_MESSAGE(pSys->bpTable[i].address == NULL, "breakpoints should be discarded");
        }
    }

    /* debugUserBreakTest - b sets a breakpoint that fires on g, and b clears it */
    static void debugUserBreakTest(void)
    {
        FICL_SYSTEM *pSys;
        FICL_VM *pVM = dbgNewVM(&pSys);
        CELL *barBody;

        /* bar compiles to: 0 lit 1, 1 ;  foo calls bar twice */
        dbgScript(pVM, ": bar 1 ;\n: foo bar bar ;");
        barBody = ficlLookup(pSys, "bar")->param;

        dbgScript(pVM, "' foo debug-xt\ni\nb");          /* breakpoint 1 on bar's lit 1 */
        TEST_ASSERT_TRUE_MESSAGE(strstr(dbgOut, "breakpoint 1 set") != NULL, "b should report slot 1");
        TEST_ASSERT_EQUAL_INT(8, pSys->nBP);
        TEST_ASSERT_TRUE(pSys->bpTable[1].address == &barBody[0]);

        /* Go: the first bar finishes and the second call stops at the breakpoint */
        dbgLen = 0;
        dbgScript(pVM, "g");
        TEST_ASSERT_TRUE_MESSAGE(strstr(dbgOut, "breakpoint 1") != NULL, "breakpoint 1 should fire");
        TEST_ASSERT_TRUE_MESSAGE(pVM->ip == &barBody[0], "should stop in the second call to bar");
        TEST_ASSERT_EQUAL_INT(1, stackDepth(pVM->pStack));
        TEST_ASSERT_TRUE_MESSAGE(!dbgIsArmed(&barBody[0], 1), "disarmed while stopped on it");

        /* Toggle it off while stopped on it */
        dbgLen = 0;
        dbgScript(pVM, "b");
        TEST_ASSERT_TRUE(strstr(dbgOut, "breakpoint 1 cleared") != NULL);
        TEST_ASSERT_TRUE(pSys->bpTable[1].address == NULL);

        dbgScript(pVM, "g");
        dbgSessionOver(pSys);
        TEST_ASSERT_EQUAL_INT(2, stackDepth(pVM->pStack));

        ficlTermSystem(pSys);
    }

    /* debugStepOntoUserBreakTest - a step landing on a user breakpoint must not overwrite it */
    static void debugStepOntoUserBreakTest(void)
    {
        FICL_SYSTEM *pSys;
        FICL_VM *pVM = dbgNewVM(&pSys);
        CELL *barBody;
        CELL orig[4];

        /* bar compiles to: 0 lit 1, 1 lit 2, 2 +, 3 ;  foo calls bar twice */
        dbgScript(pVM, ": bar 1 2 + ;\n: foo bar bar ;");
        barBody = ficlLookup(pSys, "bar")->param;
        memcpy(orig, barBody, sizeof(orig));

        dbgScript(pVM, "' foo debug-xt\ni\ni\ni\nb");    /* breakpoint 1 on bar's + */
        dbgScript(pVM, "i\ni\ni\ni");                    /* +, ;, into bar again, lit 1 */

        dbgLen = 0;
        dbgScript(pVM, "i");                             /* step from lit 2 onto + */
        TEST_ASSERT_TRUE_MESSAGE(pSys->bpTable[0].address == NULL, "step slot should defer to the user breakpoint");
        TEST_ASSERT_TRUE(strstr(dbgOut, "breakpoint 1") != NULL);
        TEST_ASSERT_TRUE(pVM->ip == &barBody[2]);

        dbgScript(pVM, "g");
        dbgSessionOver(pSys);
        TEST_ASSERT_TRUE_MESSAGE(memcmp(orig, barBody, sizeof(orig)) == 0, "original code must survive");
        TEST_ASSERT_EQUAL_INT(3, stackPopINT(pVM->pStack));
        TEST_ASSERT_EQUAL_INT(3, stackPopINT(pVM->pStack));

        ficlTermSystem(pSys);
    }

    /* debugStepOverColonTest - o runs a called colon word to completion */
    static void debugStepOverColonTest(void)
    {
        FICL_SYSTEM *pSys;
        FICL_VM *pVM = dbgNewVM(&pSys);
        CELL *fooBody;

        /* foo compiles to: 0 colon bar, 1 lit 2, 2 ; */
        dbgScript(pVM, ": bar 1 ;\n: foo bar 2 ;");
        fooBody = ficlLookup(pSys, "foo")->param;

        dbgScript(pVM, "' foo debug-xt\no");
        TEST_ASSERT_TRUE_MESSAGE(pVM->ip == &fooBody[1], "step should stop at lit 2 in foo");
        TEST_ASSERT_EQUAL_INT(1, stackDepth(pVM->pStack));
        TEST_ASSERT_EQUAL_INT(1, stackPopINT(pVM->pStack));
        stackPushINT(pVM->pStack, 1);

        dbgScript(pVM, "g");
        TEST_ASSERT_EQUAL_INT(2, stackPopINT(pVM->pStack));
        TEST_ASSERT_EQUAL_INT(1, stackPopINT(pVM->pStack));

        ficlTermSystem(pSys);
    }

    /* debugSeeTest - see decodes the original cell under a breakpoint, including ; */
    static void debugSeeTest(void)
    {
        FICL_SYSTEM *pSys;
        FICL_VM *pVM = dbgNewVM(&pSys);

        /* bar compiles to: 0 lit 1, 1 call . (2 cells), 3 ;  foo calls bar twice */
        dbgScript(pVM, ": bar 1 . ;\n: foo bar bar ;");
        dbgScript(pVM, "' foo debug-xt\ni\ni\nb\ni\nb\ni");  /* breakpoints on call and ; */

        dbgLen = 0;
        dbgScript(pVM, "x see bar");
        TEST_ASSERT_TRUE_MESSAGE(strstr(dbgOut, "*  1  call      .") != NULL, "call should list with its word");
        TEST_ASSERT_TRUE_MESSAGE(strstr(dbgOut, "*  3  ;") != NULL, "listing should end at ;");
        TEST_ASSERT_TRUE(strstr(dbgOut, "?op") == NULL);

        /* After the session, the listing has no breakpoint marks */
        dbgScript(pVM, "q");
        dbgLen = 0;
        dbgScript(pVM, "see bar");
        TEST_ASSERT_TRUE(strstr(dbgOut, "*") == NULL);

        ficlTermSystem(pSys);
    }

    /* debugNextTest - the step prompt names the next opcode and decodes its operand */
    static void debugNextTest(void)
    {
        FICL_SYSTEM *pSys;
        FICL_VM *pVM = dbgNewVM(&pSys);

        /* bar compiles to: 0 lit 7, 1 0=, 2 branch0 ->7, 3 s" hi", 5 call type, 7 lit 1, 8 ; */
        dbgScript(pVM, ": bar 7 0= if s\" hi\" type then 1 ;\n: baz bar ;");

        dbgScript(pVM, "' baz debug-xt");
        TEST_ASSERT_TRUE_MESSAGE(strstr(dbgOut, "next: colon bar\n") != NULL, "colon call should name its word");

        dbgLen = 0;
        dbgScript(pVM, "i");
        TEST_ASSERT_TRUE_MESSAGE(strstr(dbgOut, "next: lit 7\n") != NULL, "lit should show its value");

        dbgLen = 0;
        dbgScript(pVM, "i");
        TEST_ASSERT_TRUE_MESSAGE(strstr(dbgOut, "next: 0=\n") != NULL, "plain opcode should show its name only");

        dbgLen = 0;
        dbgScript(pVM, "i");
        TEST_ASSERT_TRUE_MESSAGE(strstr(dbgOut, "next: branch0 ->+5\n") != NULL, "branch target should be relative");

        dbgScript(pVM, "x drop -1");                    /* force a true flag so branch0 falls through */
        dbgLen = 0;
        dbgScript(pVM, "i");
        TEST_ASSERT_TRUE_MESSAGE(strstr(dbgOut, "next: s\" \"hi\"\n") != NULL, "string literal should show its text");

        dbgLen = 0;
        dbgScript(pVM, "i");
        TEST_ASSERT_TRUE_MESSAGE(strstr(dbgOut, "next: call type\n") != NULL, "call should name its word");

        dbgScript(pVM, "g");
        dbgSessionOver(pSys);

        ficlTermSystem(pSys);
    }

    /* debugForgetTest - FORGET releases breakpoints in reclaimed code only */
    static void debugForgetTest(void)
    {
        FICL_SYSTEM *pSys;
        FICL_VM *pVM = dbgNewVM(&pSys);
        CELL *fooBody;

        /* foo (older) executes bar (newer) through an xt */
        dbgScript(pVM, ": foo execute 2 ;\n: bar 3 4 + ;");
        fooBody = ficlLookup(pSys, "foo")->param;

        dbgScript(pVM, "' bar ' foo debug-xt\nb\ni\nb\ni"); /* breakpoint 1 in foo, 2 in bar */
        TEST_ASSERT_TRUE(pSys->bpTable[2].address != NULL);

        dbgScript(pVM, "x forget bar");
        TEST_ASSERT_TRUE_MESSAGE(pSys->bpTable[2].address == NULL, "bar's breakpoint should be released");
        TEST_ASSERT_TRUE_MESSAGE(pSys->bpTable[1].address == &fooBody[0], "foo's breakpoint should remain");
        TEST_ASSERT_TRUE(dbgIsArmed(&fooBody[0], 1));

        dbgScript(pVM, "g");
        dbgSessionOver(pSys);
        TEST_ASSERT_EQUAL_INT(2, stackPopINT(pVM->pStack));
        TEST_ASSERT_EQUAL_INT(7, stackPopINT(pVM->pStack));

        ficlTermSystem(pSys);
    }

    /* debugGrowTableTest - more user breakpoints than the initial table holds */
    static void debugGrowTableTest(void)
    {
        FICL_SYSTEM *pSys;
        FICL_VM *pVM = dbgNewVM(&pSys);
        CELL *body;
        CELL orig[11];
        int i;

        dbgScript(pVM, ": many 1 1 1 1 1 1 1 1 1 1 ;");
        body = ficlLookup(pSys, "many")->param;
        memcpy(orig, body, sizeof(orig));

        dbgScript(pVM, "' many debug-xt");
        for (i = 0; i < 9; i++)
            dbgScript(pVM, "b\ni");                    /* breakpoint on each of 9 lits */

        TEST_ASSERT_EQUAL_INT(16, pSys->nBP);
        for (i = 1; i <= 9; i++)
        {
            TEST_ASSERT_TRUE(pSys->bpTable[i].address == &body[i - 1]);
            TEST_ASSERT_TRUE(dbgIsArmed(&body[i - 1], i));
        }

        dbgScript(pVM, "g");
        dbgSessionOver(pSys);
        TEST_ASSERT_TRUE(memcmp(orig, body, sizeof(orig)) == 0);
        TEST_ASSERT_EQUAL_INT(10, stackDepth(pVM->pStack));

        ficlTermSystem(pSys);
    }

    /*
    ** debugSessionEndTest - breakpoints go away when the session ends, however
    ** it ends: go, stepping past the end, EXIT, quit, or an error. Afterwards
    ** the code is as compiled and running the word does not stop.
    */
    static void debugSessionEndTest(void)
    {
        FICL_SYSTEM *pSys;
        FICL_VM *pVM = dbgNewVM(&pSys);
        CELL *barBody;
        CELL *fooBody;
        CELL *exBody;
        CELL barOrig[2];
        CELL fooOrig[4];
        CELL exOrig[3];
        int ret;
        int i;

        /* bar: 0 lit 1, 1 ;   foo: 0 colon bar, 1 colon bar, 2 lit 2, 3 ;   ex: 0 lit 5, 1 exit, 2 lit 6 */
        dbgScript(pVM, ": bar 1 ;\n: foo bar bar 2 ;\n: ex 5 exit 6 ;");
        barBody = ficlLookup(pSys, "bar")->param;
        fooBody = ficlLookup(pSys, "foo")->param;
        exBody  = ficlLookup(pSys, "ex")->param;
        memcpy(barOrig, barBody, sizeof(barOrig));
        memcpy(fooOrig, fooBody, sizeof(fooOrig));
        memcpy(exOrig,  exBody,  sizeof(exOrig));

        /* 1. go */
        dbgScript(pVM, "' foo debug-xt\nb\ni\nb\ng");   /* breakpoints at foo[0] and bar[0] */
        TEST_ASSERT_TRUE_MESSAGE(pSys->pDebugVM == pVM, "g should stop at the breakpoint in bar");
        dbgScript(pVM, "g");
        dbgSessionOver(pSys);
        TEST_ASSERT_TRUE(memcmp(barOrig, barBody, sizeof(barOrig)) == 0);
        TEST_ASSERT_TRUE(memcmp(fooOrig, fooBody, sizeof(fooOrig)) == 0);
        stackReset(pVM->pStack);

        /* 2. step past the end */
        dbgScript(pVM, "' foo debug-xt\nb\ni\nb");
        for (i = 0; (i < 20) && (pSys->pDebugVM != NULL); i++)
            dbgScript(pVM, "i");
        dbgSessionOver(pSys);
        TEST_ASSERT_TRUE(memcmp(barOrig, barBody, sizeof(barOrig)) == 0);
        TEST_ASSERT_TRUE(memcmp(fooOrig, fooBody, sizeof(fooOrig)) == 0);
        TEST_ASSERT_EQUAL_INT(3, stackDepth(pVM->pStack));
        stackReset(pVM->pStack);

        /* 3. EXIT in the middle of the word */
        dbgScript(pVM, "' ex debug-xt\nb\ni\ni");
        dbgSessionOver(pSys);
        TEST_ASSERT_TRUE(memcmp(exOrig, exBody, sizeof(exOrig)) == 0);
        TEST_ASSERT_EQUAL_INT(1, stackDepth(pVM->pStack));
        TEST_ASSERT_EQUAL_INT(5, stackPopINT(pVM->pStack));

        /* 4. quit */
        dbgScript(pVM, "' foo debug-xt\nb\ni\nb\ni");
        ret = dbgScript(pVM, "q");
        TEST_ASSERT_EQUAL_INT(VM_ABORT, ret);
        dbgSessionOver(pSys);
        TEST_ASSERT_TRUE(memcmp(barOrig, barBody, sizeof(barOrig)) == 0);
        TEST_ASSERT_TRUE(memcmp(fooOrig, fooBody, sizeof(fooOrig)) == 0);

        /* 5. an error during the session */
        dbgScript(pVM, "' foo debug-xt\nb\ni\nb\ni");
        dbgScript(pVM, "x no-such-word-here");
        dbgSessionOver(pSys);
        TEST_ASSERT_TRUE(memcmp(barOrig, barBody, sizeof(barOrig)) == 0);
        TEST_ASSERT_TRUE(memcmp(fooOrig, fooBody, sizeof(fooOrig)) == 0);
        stackReset(pVM->pStack);

        /* Running the words now does not stop in the debugger */
        dbgLen = 0;
        ret = dbgScript(pVM, "foo ex");
        TEST_ASSERT_EQUAL_INT(VM_OUTOFTEXT, ret);
        TEST_ASSERT_TRUE(strstr(dbgOut, "dbg>") == NULL);
        TEST_ASSERT_EQUAL_INT(4, stackDepth(pVM->pStack));

        ficlTermSystem(pSys);
    }

    /* debugNestedSessionTest - debug inside a session is refused; the session continues */
    static void debugNestedSessionTest(void)
    {
        FICL_SYSTEM *pSys;
        FICL_VM *pVM = dbgNewVM(&pSys);

        dbgScript(pVM, ": foo 1 2 + ;");
        dbgScript(pVM, "' foo debug-xt\ni");

        dbgLen = 0;
        dbgScript(pVM, "x ' foo debug-xt");
        TEST_ASSERT_TRUE(strstr(dbgOut, "already debugging") != NULL);
        TEST_ASSERT_TRUE(pSys->pDebugVM == pVM);
        TEST_ASSERT_EQUAL_INT(1, stackDepth(pVM->pStack));

        dbgScript(pVM, "g");
        dbgSessionOver(pSys);
        TEST_ASSERT_EQUAL_INT(3, stackPopINT(pVM->pStack));

        ficlTermSystem(pSys);
    }

    /*
    ** debugStaleSessionTest - a session whose sentinel was unwound without
    ** vmQuit (as a CATCH outside the session would do) is discarded at the
    ** next breakpoint hit. The unwind is simulated by resetting the return
    ** stack and restart state directly.
    */
    static void debugStaleSessionTest(void)
    {
        FICL_SYSTEM *pSys;
        FICL_VM *pVM = dbgNewVM(&pSys);
        CELL *body;
        CELL orig[4];

        dbgScript(pVM, ": foo 1 2 + ;");
        body = ficlLookup(pSys, "foo")->param;
        memcpy(orig, body, sizeof(orig));

        dbgScript(pVM, "' foo debug-xt\ni\nb\ni");     /* breakpoint 1 on lit 2, armed */
        TEST_ASSERT_TRUE(dbgIsArmed(&body[1], 1));

        stackReset(pVM->rStack);                        /* unwind past the sentinel */
        stackReset(pVM->pStack);
        pVM->fRestart = false;

        dbgLen = 0;
        dbgScript(pVM, "foo");
        TEST_ASSERT_TRUE_MESSAGE(strstr(dbgOut, "dbg>") == NULL, "stale breakpoint must not stop");
        dbgSessionOver(pSys);
        TEST_ASSERT_TRUE(memcmp(orig, body, sizeof(orig)) == 0);
        TEST_ASSERT_EQUAL_INT(3, stackPopINT(pVM->pStack));

        ficlTermSystem(pSys);
    }

    /*
    ** debugOtherVMTest - a VM that does not own the session runs through a
    ** breakpoint without stopping, and leaves it armed for the owner
    */
    static void debugOtherVMTest(void)
    {
        FICL_SYSTEM *pSys;
        FICL_VM *pVM = dbgNewVM(&pSys);
        FICL_VM *pVM2;
        CELL *body;
        CELL orig[4];

        pVM2 = ficlNewVM(pSys);
        vmSetTextOut(pVM2, dbgCapture);

        /* foo compiles to: 0 lit 1, 1 lit 2, 2 +, 3 ; */
        dbgScript(pVM, ": foo 1 2 + ;");
        body = ficlLookup(pSys, "foo")->param;
        memcpy(orig, body, sizeof(orig));

        /* Owner stops at + with breakpoint 1 armed on lit 2 */
        dbgScript(pVM, "' foo debug-xt\ni\nb\ni");
        TEST_ASSERT_TRUE(pVM->ip == &body[2]);
        TEST_ASSERT_TRUE(dbgIsArmed(&body[1], 1));

        /* The other VM runs foo through the breakpoint */
        dbgLen = 0;
        dbgScript(pVM2, "foo");
        TEST_ASSERT_TRUE_MESSAGE(strstr(dbgOut, "dbg>") == NULL, "other VM must not stop");
        TEST_ASSERT_EQUAL_INT(1, stackDepth(pVM2->pStack));
        TEST_ASSERT_EQUAL_INT(3, stackPopINT(pVM2->pStack));
        TEST_ASSERT_TRUE_MESSAGE(dbgIsArmed(&body[1], 1), "breakpoint should be re-armed");
        TEST_ASSERT_TRUE_MESSAGE(pSys->pDebugVM == pVM, "owner's session should continue");

        /* The owner finishes its session normally */
        dbgScript(pVM, "g");
        dbgSessionOver(pSys);
        TEST_ASSERT_TRUE(memcmp(orig, body, sizeof(orig)) == 0);
        TEST_ASSERT_EQUAL_INT(3, stackPopINT(pVM->pStack));

        ficlTermSystem(pSys);
    }

    /* debugClearAllTest - c clears every user breakpoint; the session continues */
    static void debugClearAllTest(void)
    {
        FICL_SYSTEM *pSys;
        FICL_VM *pVM = dbgNewVM(&pSys);
        CELL *body;
        CELL orig[4];
        int i;

        /* foo compiles to: 0 lit 1, 1 lit 2, 2 +, 3 ; */
        dbgScript(pVM, ": foo 1 2 + ;");
        body = ficlLookup(pSys, "foo")->param;
        memcpy(orig, body, sizeof(orig));

        /* Breakpoints on lit 1, lit 2 and +; stopped on + */
        dbgScript(pVM, "' foo debug-xt\nb\ni\nb\ni\nb");
        TEST_ASSERT_TRUE(dbgIsArmed(&body[0], 1));
        TEST_ASSERT_TRUE(dbgIsArmed(&body[1], 2));

        dbgLen = 0;
        dbgScript(pVM, "c");
        TEST_ASSERT_TRUE(strstr(dbgOut, "3 breakpoints cleared") != NULL);
        for (i = 1; i < pSys->nBP; i++)
        {
            TEST_ASSERT_TRUE(pSys->bpTable[i].address == NULL);
        }
        TEST_ASSERT_TRUE(memcmp(orig, body, sizeof(orig)) == 0);
        TEST_ASSERT_TRUE_MESSAGE(pSys->pDebugVM == pVM, "session should continue");

        /* Nothing left to stop at: go runs to the end */
        dbgLen = 0;
        dbgScript(pVM, "g");
        TEST_ASSERT_TRUE(strstr(dbgOut, "dbg>") == NULL);
        dbgSessionOver(pSys);
        TEST_ASSERT_EQUAL_INT(3, stackPopINT(pVM->pStack));

        ficlTermSystem(pSys);
    }

#endif

int main(int argc, char **argv)
{
    int ret;
    FICL_VM *pVM;
    FICL_SYSTEM *pSys;
    int i;
    bool fUnit = false;
    bool fBench = false;

    /* Find '--test' and '--bench' anywhere on the command line */
    for (i = 1; i < argc; i++)
    {
        if (strcmp(argv[i], "--test") == 0)
        {
#if FICL_UNIT_TEST
            fUnit = true;
#else
            printf("Error: Unit tests not enabled in this build.\n");
            return 1;
#endif
        }
        else if (strcmp(argv[i], "--bench") == 0)
        {
            fBench = true;
        }
    }

#if FICL_UNIT_TEST
    if (fUnit)
    {
        UNITY_BEGIN();
        RUN_TEST(dpmUnitTest);
        RUN_TEST(wordLayoutTest);
        RUN_TEST(wordAppendBodyTest);
        RUN_TEST(hashLayoutTest);
        RUN_TEST(hashCreateTest);
        RUN_TEST(hashLookupSizesTest);
        RUN_TEST(hashZeroBucketsTest);
        RUN_TEST(vmDivModEdgeTest);
#if FICL_ROBUST > 1
        RUN_TEST(vmStackBoundsTest);
#endif
#if FICL_WANT_INTERRUPT
        RUN_TEST(vmInterruptBeginAgainTest);
        RUN_TEST(vmInterruptDoLoopTest);
        RUN_TEST(vmInterruptAckTest);
#endif
        RUN_TEST(debugUserBreakTest);
        RUN_TEST(debugStepOntoUserBreakTest);
        RUN_TEST(debugStepOverColonTest);
        RUN_TEST(debugSeeTest);
        RUN_TEST(debugNextTest);
        RUN_TEST(debugForgetTest);
        RUN_TEST(debugGrowTableTest);
        RUN_TEST(debugSessionEndTest);
        RUN_TEST(debugNestedSessionTest);
        RUN_TEST(debugStaleSessionTest);
        RUN_TEST(debugOtherVMTest);
        RUN_TEST(debugClearAllTest);
        nTestFails = UNITY_END();
        if (nTestFails > 0)
        {
            printf("***** Unit tests failed: %d *****\n", nTestFails);
            return nTestFails;
        }
    }
#endif

    pSys = ficlInitSystem(20000);
    buildTestInterface(pSys);
    pVM = ficlNewVM(pSys);

    ret = ficlEvaluate(pVM, "cr .ver 32 emit .( " __DATE__ " ) cr");
    if (fBench)                /* run benchmarks and return; takes precedence over --test */
    {
#if FICL_WANT_SOFTWORDS
        ret = ficlEvaluate(pVM, "cd test\n load bench.fr");
        ficlTermSystem(pSys);
        return (ret == VM_ERREXIT) ? 1 : 0;
#else
        ficlTermSystem(pSys);
        printf("***** Benchmarks skipped: FICL_WANT_SOFTWORDS=0 *****\n");
        return 0;
#endif
    }
    if (fUnit)                 /* run tests and return rather than going interactive */
    {
#if FICL_WANT_SOFTWORDS
        ret = ficlEvaluate(pVM, "cd test\n load ficltest.fr");
        ficlTermSystem(pSys);
        if (ret == VM_ERREXIT)
            return 1;

        if (nTestFails > 0)
            printf("***** Scripted tests failed: %d *****\n", nTestFails);
        else
            printf("***** Scripted tests passed *****\n");

        return nTestFails;
#else
        ficlTermSystem(pSys);
        printf("***** Scripted tests skipped: FICL_WANT_SOFTWORDS=0 *****\n");
        return 0;
#endif
    }

    /* Install SIGINT handler for Ctrl+C interrupt support */
#if !defined(_WIN32)
    {
        struct sigaction sa;
        sa.sa_handler = handleSIGINT;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = 0;  /* no SA_RESTART — allow reads to be interrupted */
        sigaction(SIGINT, &sa, NULL);
    }
#endif

    /* Initialize absolute path to history file */
    initHistoryPath();

    /* Load command history from file */
    loadHistory();

    /* Main REPL with line editing */
    char *line;
    int use_simple_mode = 0;  /* Use simple mode when pasting */

    while (ret != VM_USEREXIT)
    {
        /* Check if we should use simple mode (for pasted content) */
        if (use_simple_mode || inputAvailable())
        {
            line = readLineSimple("");
            use_simple_mode = 1;  /* Keep using simple mode while input is available */
        } else
        {
            line = editLine("");
            use_simple_mode = 0;
        }

        if (!line) break;

        if (line[0] != '\0')
        {
            enableISIG(pVM);
            ret = ficlExec(pVM, line);
            disableISIG();
            addHistory(line);
            saveHistoryLine(line);
        }
        free(line);

        /* If no more input available, go back to interactive mode */
        if (use_simple_mode && !inputAvailable())
        {
            use_simple_mode = 0;
        }
    }

    /* Restore terminal mode before exit */
    disableRawMode();

    ficlTermSystem(pSys);
    return 0;
}

