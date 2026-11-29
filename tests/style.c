/*
 * Style check (make style): the formatting rules of docs/STYLE.md that a program can see.
 *
 * Reads every .c and .h file under src/, tests/ and tools/ and reports, as file:line:
 *   - lines wider than MAX_COLS columns (Hangul and other wide characters count 2, a tab counts 4)
 *   - tab characters (indent with spaces)
 *   - spaces at the end of a line
 * Exit code 0 when nothing is found, 1 otherwise.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_COLS 120
#define MAX_FILE (1 << 20)

static int s_problems;

/* same rule as the terminal output (platform/terminal.c): Hangul, CJK and full-width forms take two columns */
static int is_wide(uint32_t cp)
{
    return (cp >= 0x1100 && cp <= 0x115F) || (cp >= 0x2E80 && cp <= 0xA4CF) ||
           (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0xFF00 && cp <= 0xFF60);
}

/* decode one UTF-8 character at s (at most n bytes); returns its length (1 for a broken byte) */
static int utf8_next(const unsigned char *s, size_t n, uint32_t *cp)
{
    int len = s[0] < 0x80 ? 1 : (s[0] & 0xE0) == 0xC0 ? 2 : (s[0] & 0xF0) == 0xE0 ? 3 : (s[0] & 0xF8) == 0xF0 ? 4 : 1;
    if ((size_t)len > n) len = 1;
    *cp = len == 1 ? s[0] : (uint32_t)(s[0] & (0x7F >> len));
    for (int i = 1; i < len; i++) *cp = *cp << 6 | (s[i] & 0x3F);
    return len;
}

static void report(const char *path, int line, const char *what)
{
    printf("%s:%d: %s\n", path, line, what);
    s_problems++;
}

static void check_line(const char *path, int lineno, const unsigned char *s, size_t n)
{
    int cols = 0, tab = 0;
    for (size_t i = 0; i < n;) {
        uint32_t cp;
        int len = utf8_next(s + i, n - i, &cp);
        if (cp == '\t') {
            tab = 1;
            cols += 4;
        } else {
            cols += is_wide(cp) ? 2 : 1;
        }
        i += (size_t)len;
    }
    char what[64];
    if (cols > MAX_COLS) {
        snprintf(what, sizeof what, "%d칸 (최대 %d칸)", cols, MAX_COLS);
        report(path, lineno, what);
    }
    if (tab) report(path, lineno, "탭 문자 (공백으로 들여쓰기)");
    if (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t')) report(path, lineno, "줄 끝 공백");
}

static void check_file(const char *path)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        perror(path);
        s_problems++;
        return;
    }
    static unsigned char buf[MAX_FILE];
    size_t got = 0;
    for (;;) {
        ssize_t k = read(fd, buf + got, sizeof buf - got);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) break;
        got += (size_t)k;
    }
    close(fd);
    int lineno = 1;
    size_t start = 0;
    for (size_t i = 0; i <= got; i++) {
        if (i < got && buf[i] != '\n') continue;
        size_t end = i;
        if (end > start && buf[end - 1] == '\r') end--;
        check_line(path, lineno++, buf + start, end - start);
        start = i + 1;
    }
}

static int is_source(const char *name)
{
    size_t n = strlen(name);
    return n > 2 && name[n - 2] == '.' && (name[n - 1] == 'c' || name[n - 1] == 'h');
}

/* every .c and .h below dir, skipping build output (tests/out) */
static void check_dir(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' || !strcmp(e->d_name, "out")) continue;
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(path, &st) < 0) continue;
        if (S_ISDIR(st.st_mode)) check_dir(path);
        else if (is_source(e->d_name)) check_file(path);
    }
    closedir(d);
}

int main(void)
{
    check_dir("src");
    check_dir("tests");
    check_dir("tools");
    if (s_problems) printf("규칙에 맞지 않는 곳 %d군데 (docs/STYLE.md)\n", s_problems);
    else printf("통과: 코드 형식이 docs/STYLE.md에 맞습니다\n");
    return s_problems ? 1 : 0;
}
