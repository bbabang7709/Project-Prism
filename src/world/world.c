#define _GNU_SOURCE
#include "world/world.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

const char *KIND_NAME[] = {
    "", "광원", "거울", "반투명 거울", "프리즘", "필터", "수정", "감지기", "순간이동 고리", "상자", "빛 승강기",
};

const float CHAN_COL[4][3] = { { 0.45f, 1, 0.8f }, { 1, 0.55f, 0.15f }, { 0.95f, 0.35f, 0.85f }, { 0.35f, 0.65f, 1 } };

Level g_levels[MAXLEVEL];
int g_nlevels, g_cur_level;

World g_world;

/* ---------- built-in room (when there are no level files) ---------- */

static const char *BUILTIN_MAP[ROOM_D] = {
    "################",
    "#..............#",
    "#.....M...b..B.#",
    "#....g.........#",
    "#..............#",
    "#E.P......Y....D",
    "#...........|..D",
    "#..............#",
    "#.....M.g.S..R.#",
    "#..............#",
    "#..............#",
    "################",
};

void world_use_builtin(void)
{
    Level *lv = &g_levels[0];
    memset(lv, 0, sizeof *lv);
    snprintf(lv->name, sizeof lv->name, "빛의 신전");
    for (int z = 0; z < ROOM_D; z++) memcpy(lv->map[z], BUILTIN_MAP[z], ROOM_W + 1);
    lv->rot[2][6] = 2;                                    /* starting angles that leave it unsolved */
    lv->rot[8][6] = 4;
    lv->rot[8][10] = 0;
    lv->sx = 2; lv->sz = 8; lv->face = 'E';
    g_nlevels = 1;
    g_cur_level = 0;
}

/* ---------- reading level files ---------- */

static const char MAP_CHARS[] = ".#|Dg_=EPMSbrRGBYCVWOTKhwU";
static const char OBJ_CHARS[] = "EPMSbrRGBYCVWOTKU";

/* crystals: R G B Y, C (cyan = green + blue), V (violet/magenta = red + blue), W (white = all three) */
static int is_crystal(char c) { return c && strchr("RGBYCVW", c) != NULL; }

static int vfail(char *err, size_t errlen, const char *file, int line, const char *fmt, va_list ap)
{
    char msg[160];
    vsnprintf(msg, sizeof msg, fmt, ap);
    if (line > 0) snprintf(err, errlen, "%s:%d: %s", file, line, msg);
    else snprintf(err, errlen, "%s: %s", file, msg);
    return -1;
}

static int fail(char *err, size_t errlen, const char *file, int line, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfail(err, errlen, file, line, fmt, ap);
    va_end(ap);
    return -1;
}

/* read a whole file (up to 64 KB) */
static char *slurp(const char *path, char *err, size_t errlen)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) { fail(err, errlen, path, 0, "열 수 없습니다 (%s)", strerror(errno)); return NULL; }
    struct stat st;
    if (fstat(fd, &st) < 0 || st.st_size > 65536) {
        close(fd);
        fail(err, errlen, path, 0, "파일이 너무 큽니다");
        return NULL;
    }
    char *buf = malloc((size_t)st.st_size + 1);
    size_t got = 0;
    while (buf && got < (size_t)st.st_size) {
        ssize_t n = read(fd, buf + got, (size_t)st.st_size - got);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        got += (size_t)n;
    }
    close(fd);
    if (buf) buf[got] = 0;
    return buf;
}

/* a rot or link line: its cell and value, kept until the map has been read */
typedef struct { int x, z, value, line; } CellLine;

typedef struct {
    const char *path;
    char *err;
    size_t errlen;
    Level *lv;
    int line;                           /* number of the line being read */
    int rows;                           /* map rows read so far (-1: the map line has not come yet) */
    int seen_item;                      /* an item was read: comments after it are not the description */
    int nobj, nemit, ncrystal, nportal; /* counted from the map */
    CellLine rots[MAXOBJ * 2], links[ROOM_W * ROOM_D];
    int nrots, nlinks;
} Parser;

/* an error on the line being read */
static int bad_line(Parser *p, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfail(p->err, p->errlen, p->path, p->line, fmt, ap);
    va_end(ap);
    return -1;
}

/* an error about the whole file, or about line `line` read earlier (0: no line) */
static int bad_level(Parser *p, int line, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfail(p->err, p->errlen, p->path, line, fmt, ap);
    va_end(ap);
    return -1;
}

/* ---------- the lines ---------- */

static int read_map_row(Parser *p, const char *line, size_t len)
{
    if ((int)len != ROOM_W) return bad_line(p, "지도 줄은 %d칸이어야 합니다 (지금 %zu칸)", ROOM_W, len);
    for (int x = 0; x < ROOM_W; x++) {
        char c = line[x];
        if (!strchr(MAP_CHARS, c)) return bad_line(p, "알 수 없는 지도 글자 '%c' (%d번째 칸)", c, x);
        if (!strchr(OBJ_CHARS, c)) continue;
        p->nobj++;
        p->nemit += c == 'E';
        p->ncrystal += is_crystal(c);
        p->nportal += c == 'T';
    }
    memcpy(p->lv->map[p->rows++], line, ROOM_W + 1);
    return 0;
}

/* comment lines at the top describe the room; the editor writes them back */
static void keep_note(Parser *p, const char *line, size_t len)
{
    char *note = p->lv->note;
    size_t used = strlen(note);
    if (used + len + 2 >= sizeof p->lv->note) return;
    memcpy(note + used, line, len);
    note[used + len] = '\n';
    note[used + len + 1] = 0;
}

/* "x z F" with F one of E S W N */
static int read_cell_facing(const char *arg, int *x, int *z, char *face)
{
    char f = 0;
    int ok = sscanf(arg, "%d %d %c", x, z, &f) == 3 && f && strchr("ESWN", f);
    *face = f;
    return ok;
}

/* "x z v" with 0 <= v <= hi, kept in list (up to max lines) for after the map. word and form name it in errors */
static int read_cell_value(Parser *p, const char *arg, CellLine *list, int *n, int max, int hi,
                           const char *word, const char *form)
{
    if (*n >= max) return bad_line(p, "%s 줄이 너무 많습니다", word);
    CellLine *c = &list[*n];
    if (sscanf(arg, "%d %d %d", &c->x, &c->z, &c->value) != 3 || c->value < 0 || c->value > hi)
        return bad_line(p, "%s는 \"%s\" 형식입니다", word, form);
    c->line = p->line;
    (*n)++;
    return 0;
}

static int item_name(Parser *p, const char *arg)
{
    snprintf(p->lv->name, sizeof p->lv->name, "%.60s", arg);
    return 0;
}

static int item_start(Parser *p, const char *arg)
{
    Level *lv = p->lv;
    if (!read_cell_facing(arg, &lv->sx, &lv->sz, &lv->face))
        return bad_line(p, "start는 \"start x z 방향(E S W N)\" 형식입니다");
    return 0;
}

static int item_start2(Parser *p, const char *arg)
{
    Level *lv = p->lv;
    lv->has_start2 = 1;
    if (!read_cell_facing(arg, &lv->sx2, &lv->sz2, &lv->face2))
        return bad_line(p, "start2는 \"start2 x z 방향(E S W N)\" 형식입니다");
    return 0;
}

static int item_rot(Parser *p, const char *arg)
{
    int max = (int)(sizeof p->rots / sizeof p->rots[0]);
    return read_cell_value(p, arg, p->rots, &p->nrots, max, 7, "rot", "rot x z 각도(0~7)");
}

static int item_link(Parser *p, const char *arg)
{
    int max = (int)(sizeof p->links / sizeof p->links[0]);
    return read_cell_value(p, arg, p->links, &p->nlinks, max, 3, "link", "link x z 번호(0~3)");
}

/* for the solver: someone stands on this cell (twice: two people) */
static int item_stand(Parser *p, const char *arg)
{
    Level *lv = p->lv;
    if (lv->has_stand2) return bad_line(p, "stand는 두 줄까지입니다");
    int *x = lv->has_stand ? &lv->stand2_x : &lv->stand_x, *z = lv->has_stand ? &lv->stand2_z : &lv->stand_z;
    if (sscanf(arg, "%d %d", x, z) != 2) return bad_line(p, "stand는 \"stand x z\" 형식입니다");
    if (lv->has_stand) lv->has_stand2 = 1;
    else lv->has_stand = 1;
    return 0;
}

static int item_tutorial(Parser *p, const char *arg)
{
    (void)arg;
    p->lv->tutorial = 1;
    return 0;
}

/* a two-player room; "coop x z" also tells the solver that someone stands there */
static int item_coop(Parser *p, const char *arg)
{
    Level *lv = p->lv;
    lv->coop = 1;
    if (!arg[0]) return 0;
    if (sscanf(arg, "%d %d", &lv->stand_x, &lv->stand_z) != 2)
        return bad_line(p, "coop은 \"coop\"이나 \"coop x z\" 형식입니다");
    lv->has_stand = 1;
    return 0;
}

static int inside_room(int x, int z) { return x > 0 && z > 0 && x < ROOM_W - 1 && z < ROOM_D - 1; }

/* for the solver: move the object at (x1, z1) to (x2, z2) first */
static int item_move(Parser *p, const char *arg)
{
    Level *lv = p->lv;
    int m[4];
    if (lv->nmove >= 4) return bad_line(p, "move 줄은 4개까지입니다");
    if (sscanf(arg, "%d %d %d %d", &m[0], &m[1], &m[2], &m[3]) != 4)
        return bad_line(p, "move는 \"move x1 z1 x2 z2\" 형식입니다");
    if (!inside_room(m[0], m[1]) || !inside_room(m[2], m[3])) return bad_line(p, "move의 칸이 방 안쪽이 아닙니다");
    for (int k = 0; k < 4; k++) lv->move[lv->nmove][k] = (signed char)m[k];
    lv->nmove++;
    return 0;
}

static int item_map(Parser *p, const char *arg)
{
    (void)arg;
    p->rows = 0;
    return 0;
}

static const struct {
    const char *word;
    int (*read)(Parser *p, const char *arg);
} ITEMS[] = {
    { "name", item_name },   { "start", item_start }, { "start2", item_start2 },     { "rot", item_rot },
    { "link", item_link },   { "stand", item_stand }, { "tutorial", item_tutorial }, { "coop", item_coop },
    { "move", item_move },   { "map", item_map },
};

static int read_item(Parser *p, const char *line)
{
    char word[16];
    int n = 0;
    if (sscanf(line, "%15s %n", word, &n) != 1) return 0;
    for (size_t i = 0; i < sizeof ITEMS / sizeof ITEMS[0]; i++)
        if (!strcmp(word, ITEMS[i].word)) return ITEMS[i].read(p, line + n);
    return bad_line(p, "알 수 없는 항목 '%s'", word);
}

/* one line of the file (line ends already cut off) */
static int read_line(Parser *p, char *line)
{
    size_t len = strlen(line);
    /* cut the line end (CRLF files); before the map also trailing spaces (map rows keep theirs: they are cells) */
    while (len > 0) {
        char last = line[len - 1];
        if (last != '\r' && !(p->rows < 0 && (last == ' ' || last == '\t'))) break;
        line[--len] = 0;
    }
    if (p->rows >= 0 && p->rows < ROOM_D) return read_map_row(p, line, len);
    if (line[0] == '#' && p->rows < 0 && !p->seen_item) {
        keep_note(p, line, len);
        return 0;
    }
    if (len == 0 || line[0] == '#') return 0;
    p->seen_item = 1;
    if (p->rows >= ROOM_D) return bad_line(p, "지도 뒤에 내용이 더 있습니다");
    return read_item(p, line);
}

/* ---------- checks after reading ---------- */

static int check_counts(Parser *p)
{
    if (p->rows < ROOM_D)
        return bad_level(p, 0, "지도가 %d줄이어야 합니다 (map 다음에 %d줄)", ROOM_D, p->rows < 0 ? 0 : p->rows);
    if (p->nobj > MAXOBJ) return bad_level(p, 0, "물체가 너무 많습니다 (%d개, 최대 %d개)", p->nobj, MAXOBJ);
    if (!p->nemit) return bad_level(p, 0, "광원(E)이 없습니다");
    if (!p->ncrystal) return bad_level(p, 0, "수정(R G B Y)이 없습니다");
    if (p->nportal != 0 && p->nportal != 2)
        return bad_level(p, 0, "순간이동 고리(T)는 0개나 2개여야 합니다 (지금 %d개)", p->nportal);
    return 0;
}

/* inside the walls, and floor or a plate (where someone can stand) */
static int floor_or_plate(const Level *lv, int x, int z)
{
    return inside_room(x, z) && strchr("._", lv->map[z][x]);
}

/* start cells must be empty floor; stand cells floor or a plate */
static int check_cells(Parser *p)
{
    const Level *lv = p->lv;
    if (lv->sx < 0) return bad_level(p, 0, "start 줄이 없습니다");
    if (!inside_room(lv->sx, lv->sz) || lv->map[lv->sz][lv->sx] != '.')
        return bad_level(p, 0, "시작 칸 (%d, %d)이 빈 바닥이 아닙니다", lv->sx, lv->sz);
    if (lv->has_stand2 && !floor_or_plate(lv, lv->stand2_x, lv->stand2_z))
        return bad_level(p, 0, "두 번째 stand 칸 (%d, %d)이 바닥이나 발판이 아닙니다", lv->stand2_x, lv->stand2_z);
    if (lv->has_start2 && (!inside_room(lv->sx2, lv->sz2) || lv->map[lv->sz2][lv->sx2] != '.'))
        return bad_level(p, 0, "start2 칸 (%d, %d)이 빈 바닥이 아닙니다", lv->sx2, lv->sz2);
    return 0;
}

static int in_grid(int x, int z) { return x >= 0 && z >= 0 && x < ROOM_W && z < ROOM_D; }

/* link numbers go on plates, gates and sensors */
static int apply_links(Parser *p)
{
    for (int i = 0; i < p->nlinks; i++) {
        int x = p->links[i].x, z = p->links[i].z;
        if (!in_grid(x, z) || !strchr("_=O", p->lv->map[z][x]))
            return bad_level(p, p->links[i].line, "link의 칸 (%d, %d)이 발판·창살·감지기가 아닙니다", x, z);
        p->lv->chan[z][x] = (signed char)p->links[i].value;
    }
    return 0;
}

/* starting angles go on objects */
static int apply_rots(Parser *p)
{
    for (int i = 0; i < p->nrots; i++) {
        int x = p->rots[i].x, z = p->rots[i].z;
        if (!in_grid(x, z) || !strchr(OBJ_CHARS, p->lv->map[z][x]))
            return bad_level(p, p->rots[i].line, "rot의 칸 (%d, %d)에 물체가 없습니다", x, z);
        p->lv->rot[z][x] = (signed char)p->rots[i].value;
    }
    return 0;
}

static int check_stand(Parser *p)
{
    const Level *lv = p->lv;
    if (lv->has_stand && !floor_or_plate(lv, lv->stand_x, lv->stand_z))
        return bad_level(p, 0, "coop/stand 칸 (%d, %d)이 바닥이나 발판이 아닙니다", lv->stand_x, lv->stand_z);
    return 0;
}

/* each move takes a movable object to empty floor or a plate */
static int check_moves(Parser *p)
{
    const Level *lv = p->lv;
    for (int i = 0; i < lv->nmove; i++) {
        const signed char *m = lv->move[i];
        if (!strchr("PMSbrKU", lv->map[m[1]][m[0]]) || !strchr("._", lv->map[m[3]][m[2]]))
            return bad_level(p, 0, "move %d %d %d %d: 움직일 수 있는 물체를 빈 바닥이나 발판으로 옮겨야 합니다",
                             m[0], m[1], m[2], m[3]);
    }
    return 0;
}

static int parse_level(const char *path, Level *lv, char *err, size_t errlen)
{
    char *text = slurp(path, err, errlen);
    if (!text) return -1;
    memset(lv, 0, sizeof *lv);
    lv->sx = -1;
    Parser p = { .path = path, .err = err, .errlen = errlen, .lv = lv, .rows = -1 };

    char *start = text;
    /* skip a UTF-8 BOM (Windows Notepad adds one); strncmp so short files are never read past their end */
    if (!strncmp(start, "\xEF\xBB\xBF", 3)) start += 3;
    int rc = 0;
    for (char *line = start, *next; line && rc == 0; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        p.line++;
        rc = read_line(&p, line);
    }
    free(text);
    if (rc) return rc;

    if (check_counts(&p) || check_cells(&p) || apply_links(&p)) return -1;
    if (check_stand(&p) || apply_rots(&p) || check_moves(&p)) return -1;

    if (!lv->name[0]) {                                   /* no name line: the file name */
        const char *base = strrchr(path, '/');
        snprintf(lv->name, sizeof lv->name, "%.60s", base ? base + 1 : path);
    }
    return 0;
}

static int by_name(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

int world_load_levels(const char *dir, char *err, size_t errlen)
{
    DIR *d = opendir(dir);
    if (!d) return 0;
    char *names[MAXLEVEL + 1];
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        size_t len = strlen(e->d_name);
        if (len < 5 || strcmp(e->d_name + len - 4, ".lvl")) continue;
        if (n == MAXLEVEL) {
            closedir(d);
            for (int i = 0; i < n; i++) free(names[i]);
            return fail(err, errlen, dir, 0, "방 파일이 너무 많습니다 (최대 %d개)", MAXLEVEL);
        }
        names[n++] = strdup(e->d_name);
    }
    closedir(d);
    qsort(names, (size_t)n, sizeof names[0], by_name);
    int rc = 0;
    for (int i = 0; i < n; i++) {
        char path[512];
        snprintf(path, sizeof path, "%s/%s", dir, names[i]);
        if (rc == 0 && parse_level(path, &g_levels[i], err, errlen) < 0) rc = -1;
        if (rc == 0) snprintf(g_levels[i].file, sizeof g_levels[i].file, "%.60s", names[i]);
        free(names[i]);
    }
    if (rc < 0) return -1;
    g_nlevels = n;
    g_cur_level = 0;
    /* a reload passes g_level_dir itself: snprintf onto itself would empty it, so copy through a buffer */
    if (n && dir != g_level_dir) {
        char copy[sizeof g_level_dir];
        snprintf(copy, sizeof copy, "%.250s", dir);
        memcpy(g_level_dir, copy, sizeof copy);
    }
    return n;
}

/* ---------- checking and saving rooms (editor) ---------- */

char g_level_dir[256] = "levels";

/* -1, with the reason in err */
static int refuse(char *err, size_t errlen, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static int refuse(char *err, size_t errlen, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, errlen, fmt, ap);
    va_end(ap);
    return -1;
}

int world_check_level(const Level *lv, char *err, size_t errlen)
{
    int nobj = 0, nemit = 0, ncrystal = 0, nportal = 0;
    for (int z = 0; z < ROOM_D; z++)
        for (int x = 0; x < ROOM_W; x++) {
            char c = lv->map[z][x];
            int border = x == 0 || z == 0 || x == ROOM_W - 1 || z == ROOM_D - 1;
            if (!strchr(MAP_CHARS, c)) return refuse(err, errlen, "(%d, %d)에 알 수 없는 글자 '%c'", x, z, c);
            if (border && c != '#' && c != 'D')
                return refuse(err, errlen, "테두리 (%d, %d)는 벽이나 문이어야 해요", x, z);
            if (!strchr(OBJ_CHARS, c)) continue;
            nobj++;
            nemit += c == 'E';
            ncrystal += is_crystal(c);
            nportal += c == 'T';
        }
    if (nobj > MAXOBJ) return refuse(err, errlen, "물체가 너무 많아요 (%d개, 최대 %d개)", nobj, MAXOBJ);
    if (!nemit) return refuse(err, errlen, "광원이 없어요");
    if (!ncrystal) return refuse(err, errlen, "수정이 없어요");
    if (nportal != 0 && nportal != 2)
        return refuse(err, errlen, "순간이동 고리는 0개나 2개여야 해요 (지금 %d개)", nportal);
    if (lv->map[lv->sz][lv->sx] != '.')
        return refuse(err, errlen, "시작 칸 (%d, %d)이 빈 바닥이 아니에요", lv->sx, lv->sz);
    if (lv->has_start2) {
        int same_as_first = lv->sx2 == lv->sx && lv->sz2 == lv->sz;
        if (!inside_room(lv->sx2, lv->sz2) || lv->map[lv->sz2][lv->sx2] != '.' || same_as_first)
            return refuse(err, errlen, "2번 시작 칸 (%d, %d)이 빈 바닥이 아니에요", lv->sx2, lv->sz2);
    }
    for (int z = 0; z < ROOM_D; z++)
        for (int x = 0; x < ROOM_W; x++)
            if (lv->chan[z][x] < 0 || lv->chan[z][x] > 3)
                return refuse(err, errlen, "(%d, %d)의 연결 번호가 0~3이 아니에요", x, z);
    return 0;
}

/* write the whole buffer (partial writes, EINTR) */
static int write_all_fd(int fd, const char *p, size_t n)
{
    while (n > 0) {
        ssize_t k = write(fd, p, n);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return -1;
        p += k;
        n -= (size_t)k;
    }
    return 0;
}

/* a level file being written; n grows past the buffer when it does not fit (checked at the end) */
typedef struct {
    char buf[4096];
    size_t n;
} Text;

static void appendf(Text *t, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void appendf(Text *t, const char *fmt, ...)
{
    if (t->n >= sizeof t->buf) return;
    va_list ap;
    va_start(ap, fmt);
    t->n += (size_t)vsnprintf(t->buf + t->n, sizeof t->buf - t->n, fmt, ap);
    va_end(ap);
}

/* the level file for lv, in the same order as the hand-written files */
static void write_level_text(const Level *lv, Text *t)
{
    /* the original file's description comment back; a short header for a new room */
    appendf(t, "%s", lv->note[0] ? lv->note : "# PRISM 방 파일 (레벨 에디터로 만듦)\n");
    appendf(t, "name %s\n", lv->name[0] ? lv->name : "이름 없는 방");
    appendf(t, "start %d %d %c\n", lv->sx, lv->sz, lv->face ? lv->face : 'E');
    if (lv->has_start2) appendf(t, "start2 %d %d %c\n", lv->sx2, lv->sz2, lv->face2 ? lv->face2 : 'W');
    if (lv->tutorial) appendf(t, "tutorial\n");
    if (lv->coop && lv->has_stand) appendf(t, "coop %d %d\n", lv->stand_x, lv->stand_z);
    else if (lv->coop) appendf(t, "coop\n");
    else if (lv->has_stand) appendf(t, "stand %d %d\n", lv->stand_x, lv->stand_z);
    if (lv->has_stand2) appendf(t, "stand %d %d\n", lv->stand2_x, lv->stand2_z);

    /* link numbers, only those still on plate, gate or sensor cells */
    for (int z = 0; z < ROOM_D; z++)
        for (int x = 0; x < ROOM_W; x++)
            if (lv->chan[z][x] && strchr("_=O", lv->map[z][x])) appendf(t, "link %d %d %d\n", x, z, lv->chan[z][x]);

    /* move lines that still fit the edited map */
    for (int i = 0; i < lv->nmove && i < 4; i++) {
        const signed char *m = lv->move[i];
        if (strchr("PMSbrKU", lv->map[m[1]][m[0]]) && strchr("._", lv->map[m[3]][m[2]]))
            appendf(t, "move %d %d %d %d\n", m[0], m[1], m[2], m[3]);
    }

    /* mirrors and half mirrors get a rot line even at angle 0 (like the hand-written files: shows the start) */
    for (int z = 0; z < ROOM_D; z++)
        for (int x = 0; x < ROOM_W; x++) {
            char c = lv->map[z][x];
            int turned = lv->rot[z][x] && strchr(OBJ_CHARS, c);
            if (c == 'M' || c == 'S' || turned) appendf(t, "rot %d %d %d\n", x, z, lv->rot[z][x]);

        }

    appendf(t, "map\n");
    for (int z = 0; z < ROOM_D; z++) appendf(t, "%.*s\n", ROOM_W, lv->map[z]);
}

int world_save_level(const Level *lv, const char *file, char *err, size_t errlen)
{
    if (world_check_level(lv, err, errlen) < 0) return -1;
    Text text;
    text.n = 0;
    write_level_text(lv, &text);
    if (text.n >= sizeof text.buf) return refuse(err, errlen, "방 파일이 너무 커요");

    /* the folder may not exist if only the built-in room was used */
    mkdir(g_level_dir, 0755);
    char path[512], tmp[512];
    snprintf(path, sizeof path, "%s/%s", g_level_dir, file);
    snprintf(tmp, sizeof tmp, "%s/.%s.tmp", g_level_dir, file);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) { snprintf(err, errlen, "%s: %s", tmp, strerror(errno)); return -1; }
    if (write_all_fd(fd, text.buf, text.n) < 0 || fsync(fd) < 0) {
        snprintf(err, errlen, "%s: %s", tmp, strerror(errno));
        close(fd);
        unlink(tmp);
        return -1;
    }
    close(fd);
    if (rename(tmp, path) < 0) {                          /* swap it in at once */
        snprintf(err, errlen, "%s: %s", path, strerror(errno));
        unlink(tmp);
        return -1;
    }
    return 0;
}

void world_new_file_name(char *out, size_t n)
{
    int best = 0;
    DIR *d = opendir(g_level_dir);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            int k = atoi(e->d_name);
            size_t len = strlen(e->d_name);
            if (len > 4 && !strcmp(e->d_name + len - 4, ".lvl") && k > best) best = k;
        }
        closedir(d);
    }
    snprintf(out, n, "%02d-custom.lvl", best + 1);
}

int world_room_number(int i)
{
    if (i < 0 || i >= g_nlevels) return i + 1;
    int n = atoi(g_levels[i].file);
    return n > 0 ? n : i + 1;
}

void world_drop_coop(void)
{
    int n = 0;
    for (int i = 0; i < g_nlevels; i++)
        if (!g_levels[i].coop) g_levels[n++] = g_levels[i];
    if (n) g_nlevels = n;                               /* keep the list if it has only two-player rooms */
}

/* ---------- building a room ---------- */

static void add_obj(int kind, int x, int z, int rot, int movable, float r, float g, float b)
{
    Obj *o = &g_world.obj[g_world.nobj++];
    memset(o, 0, sizeof *o);
    o->kind = kind; o->x = x; o->z = z; o->rot = rot; o->movable = movable;
    o->col[0] = r; o->col[1] = g; o->col[2] = b;
    g_world.objat[z][x] = g_world.nobj;
}

void load_level(void)
{
    const Level *lv = &g_levels[g_cur_level];
    memset(g_world.blk, 0, sizeof g_world.blk);
    memset(g_world.objat, 0, sizeof g_world.objat);
    g_world.nobj = 0;
    for (int z = 0; z < ROOM_D; z++)
        for (int x = 0; x < ROOM_W; x++) g_world.chan[z][x] = (signed char)(lv->chan[z][x] & 3);
    for (int z = 0; z < ROOM_D; z++)
        for (int x = 0; x < ROOM_W; x++) {
            char c = lv->map[z][x];
            int rot = lv->rot[z][x];
            g_world.blk[0][z][x] = B_FLOOR;
            switch (c) {
            case '#': for (int y = 1; y < ROOM_H; y++) g_world.blk[y][z][x] = B_WALL; break;
            case '|': g_world.blk[1][z][x] = g_world.blk[2][z][x] = B_WALL; break;
            case 'D': g_world.blk[1][z][x] = g_world.blk[2][z][x] = B_DOOR; g_world.blk[3][z][x] = B_WALL; break;
            case 'g': g_world.blk[1][z][x] = B_GLASS; break;
            case '_': g_world.blk[0][z][x] = B_PLATE; break;
            case '=': g_world.blk[1][z][x] = g_world.blk[2][z][x] = B_GATE; break;
            /* a low opening in a wall */
            case 'h': g_world.blk[0][z][x] = B_HATCH; g_world.blk[2][z][x] = g_world.blk[3][z][x] = B_WALL; break;
            case 'w': g_world.blk[1][z][x] = B_WALL; break;                                   /* low wall: knee high */
            case 'E': add_obj(O_EMIT, x, z, rot, 0, 1, 1, 1); break;
            case 'P': add_obj(O_PRISM, x, z, rot, 1, 0, 0, 0); break;
            case 'M': add_obj(O_MIRROR, x, z, rot, 1, 0, 0, 0); break;
            case 'S': add_obj(O_SPLIT, x, z, rot, 1, 0, 0, 0); break;
            case 'b': add_obj(O_FILTER, x, z, rot, 1, 0.2f, 0.35f, 1); break;
            case 'r': add_obj(O_FILTER, x, z, rot, 1, 1, 0.1f, 0.1f); break;
            case 'R': add_obj(O_CRYSTAL, x, z, rot, 0, 1, 0, 0); break;
            case 'G': add_obj(O_CRYSTAL, x, z, rot, 0, 0, 1, 0); break;
            case 'B': add_obj(O_CRYSTAL, x, z, rot, 0, 0, 0, 1); break;
            case 'Y': add_obj(O_CRYSTAL, x, z, rot, 0, 1, 1, 0); break;
            case 'C': add_obj(O_CRYSTAL, x, z, rot, 0, 0, 1, 1); break;   /* cyan: green + blue */
            case 'V': add_obj(O_CRYSTAL, x, z, rot, 0, 1, 0, 1); break;   /* magenta: red + blue */
            case 'W': add_obj(O_CRYSTAL, x, z, rot, 0, 1, 1, 1); break;   /* white: all three */
            case 'U': add_obj(O_LIFT, x, z, rot, 1, 0.75f, 0.95f, 1); break;   /* light lift (movable) */
            case 'O': {                                   /* col: colour shown when lit (differs per link number) */
                const float *c = CHAN_COL[lv->chan[z][x] & 3];
                add_obj(O_SENSOR, x, z, rot, 0, c[0], c[1], c[2]);
                break;
            }
            case 'T': add_obj(O_PORTAL, x, z, rot, 0, 0.8f, 0.35f, 1); break;
            case 'K': add_obj(O_BOX, x, z, rot, 1, 0.75f, 0.5f, 0.28f); break;
            }
        }
}

void world_set_door(int open)
{
    const Level *lv = &g_levels[g_cur_level];
    for (int z = 0; z < ROOM_D; z++)
        for (int x = 0; x < ROOM_W; x++)
            if (lv->map[z][x] == 'D') g_world.blk[1][z][x] = g_world.blk[2][z][x] = open ? B_AIR : B_DOOR;
}

int world_is_door(int x, int z)
{
    return x >= 0 && z >= 0 && x < ROOM_W && z < ROOM_D && g_levels[g_cur_level].map[z][x] == 'D';
}

void world_set_plate(int x, int z, int pressed)
{
    g_world.blk[0][z][x] = pressed ? B_PLATE_ON : B_PLATE;
}

void world_set_gate(int x, int z, int open)
{
    g_world.blk[1][z][x] = g_world.blk[2][z][x] = open ? B_AIR : B_GATE;
}
