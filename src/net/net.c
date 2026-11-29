#define _GNU_SOURCE
#include "net/net.h"
#include "game/tutorial.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "game/game.h"
#include "platform/clock.h"
#include "world/world.h"

enum { M_HELLO = 1, M_WELCOME, M_LEVEL, M_STATE, M_INPUT, M_ACTION, M_BYE };
#define MAGIC 0x5052534Du                 /* 'PRSM' */
/* protocol version, raised whenever a message changes: 2 play time, 3 sensors/portals/boxes, 4 undo, 5 hint,
 * 6 split rooms, 7 mouse look, 8 jump height, 9 tutorial step, long messages, lifts */
#define VERSION 9
#define MAXMSG 2048

typedef struct {
    int fd;
    unsigned char in[8192];               /* received bytes not handled yet */
    int len;
    int ready;                            /* HELLO/WELCOME exchanged */
    int64_t since;                        /* time of connecting (ms) */
} Conn;

/* host: drop a connection that sends no HELLO within this time (no slot squatting) */
#define HELLO_WAIT_MS 5000

static int s_mode = NET_OFF;
static int s_listen = -1, s_port;
static Conn s_peer = { .fd = -1 };
static int s_sent_level = -1;             /* host: room sent last */
static int s_last_seq = -1;               /* joiner: number of the last message received */
static int s_got_level, s_got_state;      /* joiner: first full state received */
static char s_addr[96];                   /* address to show */
static char s_status[160], s_lost[160];

int net_mode(void) { return s_mode; }
const char *net_lost(void) { return s_lost[0] ? s_lost : NULL; }

/* ---------- building and reading messages ---------- */

typedef struct { unsigned char b[MAXMSG]; int n; } Buf;
typedef struct { const unsigned char *p; int n, i, bad; } Rd;

static void put8(Buf *w, unsigned v) { if (w->n < MAXMSG) w->b[w->n++] = (unsigned char)v; }
static void put16(Buf *w, unsigned v) { put8(w, v >> 8); put8(w, v); }
static void put32(Buf *w, uint32_t v) { put16(w, v >> 16); put16(w, v & 0xFFFF); }
static void putf(Buf *w, float f) { uint32_t u; memcpy(&u, &f, 4); put32(w, u); }
static void putbytes(Buf *w, const void *p, int n)
{
    const unsigned char *b = p;
    for (int i = 0; i < n; i++) put8(w, b[i]);
}

static unsigned get8(Rd *r) { if (r->i >= r->n) { r->bad = 1; return 0; } return r->p[r->i++]; }
static unsigned get16(Rd *r) { unsigned h = get8(r); return h << 8 | get8(r); }
static uint32_t get32(Rd *r) { uint32_t h = get16(r); return h << 16 | get16(r); }
static float getf(Rd *r) { uint32_t u = get32(r); float f; memcpy(&f, &u, 4); return f; }

/* not NaN or infinity. -ffast-math may fold isfinite() to always true, so check the exponent bits */
static int finite_f(float f)
{
    uint32_t u;
    memcpy(&u, &f, 4);
    return (u >> 23 & 0xFF) != 0xFF;
}
static void getbytes(Rd *r, void *p, int n)
{
    unsigned char *b = p;
    for (int i = 0; i < n; i++) b[i] = (unsigned char)get8(r);
}

/* send a whole message; if the send buffer is full, wait a little (up to 200 ms) */
static int send_msg(int fd, int type, const Buf *w)
{
    unsigned char out[3 + MAXMSG];
    out[0] = (unsigned char)type;
    out[1] = (unsigned char)(w->n >> 8);
    out[2] = (unsigned char)w->n;
    memcpy(out + 3, w->b, (size_t)w->n);
    size_t len = 3 + (size_t)w->n, off = 0;
    while (off < len) {
        ssize_t k = send(fd, out + off, len - off, MSG_NOSIGNAL);
        if (k > 0) { off += (size_t)k; continue; }
        if (k < 0 && errno == EINTR) continue;
        if (k < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct pollfd p = { fd, POLLOUT, 0 };
            if (poll(&p, 1, 200) > 0) continue;
        }
        return -1;
    }
    return 0;
}

static void send_bye(int fd, const char *why)
{
    Buf w = { .n = 0 };
    putbytes(&w, why, (int)strlen(why));
    send_msg(fd, M_BYE, &w);
}

/* make fd non-blocking (send small messages at once). -1 if fcntl fails: a blocking socket would stall the poll loop */
static int set_nonblock(int fd)
{
    int fl = fcntl(fd, F_GETFL);
    if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0) return -1;
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);   /* optional: only latency */
    return 0;
}

/* ---------- host -> joiner ---------- */

static int send_level(int fd)
{
    const Level *lv = &g_levels[g_cur_level];
    Buf w = { .n = 0 };
    put8(&w, (unsigned)g_cur_level);
    put8(&w, (unsigned)g_nlevels);
    putbytes(&w, lv->name, sizeof lv->name);
    for (int z = 0; z < ROOM_D; z++) putbytes(&w, lv->map[z], ROOM_W);
    for (int z = 0; z < ROOM_D; z++) putbytes(&w, lv->rot[z], ROOM_W);
    put8(&w, (unsigned)lv->sx);
    put8(&w, (unsigned)lv->sz);
    put8(&w, (unsigned char)lv->face);
    put8(&w, (unsigned)lv->coop);
    for (int z = 0; z < ROOM_D; z++) putbytes(&w, lv->chan[z], ROOM_W);
    put8(&w, (unsigned)lv->has_start2);
    put8(&w, (unsigned)lv->sx2);
    put8(&w, (unsigned)lv->sz2);
    put8(&w, (unsigned char)lv->face2);
    return send_msg(fd, M_LEVEL, &w);
}

static int send_state(int fd, int to)
{
    Buf w = { .n = 0 };
    put8(&w, (unsigned)g_cur_level);
    put8(&w, (unsigned)g_play.solved);
    put8(&w, (unsigned)g_play.cleared);
    put16(&w, (unsigned)g_play.moves);
    put32(&w, (uint32_t)g_play.ticks);
    put16(&w, (unsigned)g_play.total_moves);
    for (int i = 0; i < MAXPLAYER; i++) {
        const Player *p = &g_pl[i];
        put8(&w, (unsigned)p->on);
        putf(&w, p->x); putf(&w, p->z); putf(&w, p->yaw); putf(&w, p->pitch); putf(&w, p->y);
        put8(&w, (unsigned char)(signed char)p->carry);
        put8(&w, (unsigned char)(signed char)p->tobj);
        put8(&w, (unsigned char)(signed char)p->tx);
        put8(&w, (unsigned char)(signed char)p->tz);
        put8(&w, (unsigned)(p->hint_t > 255 ? 255 : p->hint_t));
        put8(&w, (unsigned char)(signed char)p->hint_obj);
        put8(&w, (unsigned char)(signed char)p->hint_x);
        put8(&w, (unsigned char)(signed char)p->hint_z);
        put8(&w, (unsigned)p->tut);
    }
    const Player *p = &g_pl[to];
    int ml = (int)strlen(p->msg);
    put16(&w, (unsigned)p->msg_seq & 0xFFFF);
    put16(&w, (unsigned)ml);                              /* messages may be several lines (room introductions) */
    putbytes(&w, p->msg, ml);
    put8(&w, (unsigned)g_world.nobj);
    for (int i = 0; i < g_world.nobj; i++) {
        put8(&w, (unsigned)g_world.obj[i].x); put8(&w, (unsigned)g_world.obj[i].z);
        put8(&w, (unsigned)g_world.obj[i].rot); put8(&w, (unsigned)g_world.obj[i].held);
    }
    return send_msg(fd, M_STATE, &w);
}

/* ---------- joiner: applying what arrived ---------- */

/* A received room is parsed into a temporary and used only if it checks out, so a broken or hostile host
 * (too many objects, unknown characters, start cell out of range) cannot corrupt the joiner's memory */
static void apply_level(Rd *r)
{
    int idx = (int)get8(r), n = (int)get8(r);
    if (idx >= MAXLEVEL || n > MAXLEVEL || idx >= n) { r->bad = 1; return; }
    Level lv;
    memset(&lv, 0, sizeof lv);
    getbytes(r, lv.name, sizeof lv.name);
    lv.name[sizeof lv.name - 1] = 0;
    for (int z = 0; z < ROOM_D; z++) { getbytes(r, lv.map[z], ROOM_W); lv.map[z][ROOM_W] = 0; }
    for (int z = 0; z < ROOM_D; z++) getbytes(r, lv.rot[z], ROOM_W);
    lv.sx = (int)get8(r);
    lv.sz = (int)get8(r);
    lv.face = (char)get8(r);
    lv.coop = (int)get8(r);
    for (int z = 0; z < ROOM_D; z++) getbytes(r, lv.chan[z], ROOM_W);
    lv.has_start2 = (int)get8(r) != 0;
    lv.sx2 = (int)get8(r);
    lv.sz2 = (int)get8(r);
    lv.face2 = (char)get8(r);
    if (r->bad) return;
    char err[160];
    int bad_start = lv.sx >= ROOM_W || lv.sz >= ROOM_D;
    int bad_start2 = lv.has_start2 && (lv.sx2 >= ROOM_W || lv.sz2 >= ROOM_D || !lv.face2 || !strchr("ESWN", lv.face2));
    if (bad_start || bad_start2 || world_check_level(&lv, err, sizeof err) < 0) {
        r->bad = 1;
        return;
    }
    for (int z = 0; z < ROOM_D; z++)
        for (int x = 0; x < ROOM_W; x++) lv.rot[z][x] &= 7;
    g_levels[idx] = lv;
    g_nlevels = n;
    g_cur_level = idx;
    load_level();
    s_got_level = 1;
}

/* range-check a player's state as it arrived: object numbers index arrays on screen and coordinates
 * become cell numbers. yaw and pitch are checked before they are used */
static int player_state_ok(const Player *p, float yaw, float pitch)
{
    if (!finite_f(p->x) || !finite_f(p->z) || !finite_f(p->y) || !finite_f(yaw) || !finite_f(pitch)) return 0;
    if (p->y < 0 || p->y > JUMP_MAX) return 0;
    if (p->x < 0 || p->z < 0 || p->x > ROOM_W || p->z > ROOM_D) return 0;
    if (p->carry < -1 || p->carry >= g_world.nobj || p->tobj < -1 || p->tobj >= g_world.nobj) return 0;
    if (p->tx < -1 || p->tx >= ROOM_W || p->tz < -1 || p->tz >= ROOM_D) return 0;
    if (p->hint_obj < -1 || p->hint_obj >= g_world.nobj) return 0;
    if (p->hint_x < -1 || p->hint_x >= ROOM_W || p->hint_z < -1 || p->hint_z >= ROOM_D) return 0;
    return p->tut <= TUT_STEPS;
}

static void apply_state(Rd *r)
{
    int level = (int)get8(r);
    int solved = (int)get8(r);
    g_play.cleared = (int)get8(r);
    g_play.moves = (int)get16(r);
    g_play.ticks = (int)get32(r);
    g_play.total_moves = (int)get16(r);
    (void)solved;                                       /* light is recomputed below */
    for (int i = 0; i < MAXPLAYER; i++) {
        Player *p = &g_pl[i];
        p->on = (int)get8(r);
        float yw, pt;
        p->x = getf(r); p->z = getf(r); yw = getf(r); pt = getf(r); p->y = getf(r);
        /* while my mouse sets my view, ignore the view the host sends back */
        if (!(i == g_me && g_look_local)) { p->yaw = yw; p->pitch = pt; }
        p->carry = (signed char)get8(r);
        p->tobj = (signed char)get8(r);
        p->tx = (signed char)get8(r);
        p->tz = (signed char)get8(r);
        p->hint_t = (int)get8(r);
        p->hint_obj = (signed char)get8(r);
        p->hint_x = (signed char)get8(r);
        p->hint_z = (signed char)get8(r);
        p->tut = (int)get8(r);
        if (!player_state_ok(p, yw, pt)) {
            r->bad = 1;
            return;
        }
    }
    int seq = (int)get16(r), ml = (int)get16(r);
    char msg[sizeof g_pl[0].msg];
    if (ml >= (int)sizeof msg) { r->bad = 1; return; }
    getbytes(r, msg, ml);
    msg[ml] = 0;
    int nobj = (int)get8(r);
    if (r->bad || level != g_cur_level || nobj != g_world.nobj) { r->bad = 1; return; }
    memset(g_world.objat, 0, sizeof g_world.objat);
    for (int i = 0; i < nobj; i++) {
        Obj *o = &g_world.obj[i];
        o->x = (int)get8(r); o->z = (int)get8(r); o->rot = (int)get8(r) & 7; o->held = (int)get8(r) != 0;
        if (o->x >= ROOM_W || o->z >= ROOM_D) { r->bad = 1; return; }
        if (!o->held) g_world.objat[o->z][o->x] = i + 1;
    }
    Player *me = &g_pl[g_me];
    if (seq != s_last_seq) {                            /* a new message */
        snprintf(me->msg, sizeof me->msg, "%s", msg);
        me->msg_t = me->hint_t > 90 ? me->hint_t : 90;   /* a hint message lasts as long as the hint */
        if (strchr(msg, '\n')) me->msg_t = 30 * 10;     /* a room introduction card: ten seconds */
        s_last_seq = seq;
    }
    game_simulate();                                    /* recompute beams and crystals from the received objects */
    s_got_state = 1;
}

/* ---------- handling received messages ---------- */

static void drop_peer(const char *why)
{
    if (s_peer.fd >= 0) close(s_peer.fd);
    int was_ready = s_peer.ready;
    s_peer = (Conn){ .fd = -1 };
    if (s_mode == NET_HOST) {
        if (was_ready) game_leave(1);
    } else if (!s_lost[0]) {
        snprintf(s_lost, sizeof s_lost, "%s", why);
    }
}

static void dispatch(int type, Rd *r)
{
    if (s_mode == NET_HOST) {
        if (type == M_HELLO) {
            uint32_t magic = get32(r);
            unsigned ver = get16(r);
            if (r->bad || magic != MAGIC || ver != VERSION) {
                send_bye(s_peer.fd, "PRISM 버전이 다릅니다");
                drop_peer("버전 다름");
                return;
            }
            s_peer.ready = 1;
            game_join(1);
            Buf w = { .n = 0 };
            put8(&w, 1);
            send_msg(s_peer.fd, M_WELCOME, &w);
            if (send_level(s_peer.fd) < 0) { drop_peer(""); return; }
            s_sent_level = g_cur_level;
            send_state(s_peer.fd, 1);
        } else if (!s_peer.ready) {
            r->bad = 1;
        } else if (type == M_INPUT) {
            unsigned keys = get16(r), fp = get8(r);
            float walk = getf(r);
            unsigned look = get8(r);                          /* 1: the joiner's mouse-set view follows */
            float lyaw = 0, lpitch = 0;
            if (look) { lyaw = getf(r); lpitch = getf(r); }
            if (r->bad) return;
            if (look && finite_f(lyaw) && finite_f(lpitch)) {
                g_pl[1].yaw = fmodf(lyaw, 2 * PI);
                g_pl[1].pitch = fmaxf(-1.3f, fminf(0.9f, lpitch));
            }
            g_pl[1].keys = keys;
            g_pl[1].fp = fp != 0;
            /* NaN or infinity would corrupt the joiner's position */
            g_pl[1].walk_yaw = finite_f(walk) ? fmodf(walk, 2 * PI) : 0;
        } else if (type == M_ACTION) {
            int act = (int)get8(r);
            if (!r->bad) game_action(1, act);
        }
    } else {
        if (type == M_WELCOME) {
            int idx = (int)get8(r);
            if (r->bad || idx < 0 || idx >= MAXPLAYER) { r->bad = 1; return; }
            g_me = idx;
            g_pl[idx].fp = 1;
            s_peer.ready = 1;
        } else if (type == M_LEVEL) apply_level(r);
        else if (type == M_STATE) { if (s_got_level) apply_state(r); }
        else if (type == M_BYE) {
            char why[128];
            int n = r->n < (int)sizeof why - 1 ? r->n : (int)sizeof why - 1;
            getbytes(r, why, n);
            why[n] = 0;
            snprintf(s_lost, sizeof s_lost, "%s", why);
        }
    }
}

/* read what is available and handle every complete message.
 * If the peer closed, handle what arrived first (e.g. the reason in a BYE) before dropping it */
static void read_peer(void)
{
    int closed = 0;
    for (;;) {
        ssize_t k = recv(s_peer.fd, s_peer.in + s_peer.len, sizeof s_peer.in - (size_t)s_peer.len, 0);
        if (k > 0) { s_peer.len += (int)k; if (s_peer.len < (int)sizeof s_peer.in) continue; }
        else if (k == 0) closed = 1;
        else if (errno == EINTR) continue;
        else if (errno != EAGAIN && errno != EWOULDBLOCK) closed = 1;
        break;
    }
    int i = 0;
    while (s_peer.len - i >= 3) {
        int type = s_peer.in[i], plen = s_peer.in[i + 1] << 8 | s_peer.in[i + 2];
        if (plen > MAXMSG) { drop_peer("잘못된 메시지를 받았어요"); return; }
        if (s_peer.len - i < 3 + plen) break;
        Rd r = { s_peer.in + i + 3, plen, 0, 0 };
        dispatch(type, &r);
        if (s_peer.fd < 0) return;                      /* dropped while handling */
        if (r.bad) { drop_peer("잘못된 메시지를 받았어요"); return; }
        i += 3 + plen;
    }
    memmove(s_peer.in, s_peer.in + i, (size_t)(s_peer.len - i));
    s_peer.len -= i;
    if (closed) drop_peer(s_mode == NET_HOST ? "" : "호스트와 연결이 끊어졌어요");
}

/* ---------- host ---------- */

/* one IPv4 address other computers can reach (127.0.0.1 if none) */
static void local_ip(char *out, size_t n)
{
    snprintf(out, n, "127.0.0.1");
    struct ifaddrs *list;
    if (getifaddrs(&list) < 0) return;
    for (struct ifaddrs *a = list; a; a = a->ifa_next) {
        if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET) continue;
        const struct sockaddr_in *sin = (const struct sockaddr_in *)a->ifa_addr;
        if ((ntohl(sin->sin_addr.s_addr) >> 24) == 127) continue;
        inet_ntop(AF_INET, &sin->sin_addr, out, (socklen_t)n);
        break;
    }
    freeifaddrs(list);
}

int net_host(int port, char *err, size_t errlen)
{
    s_listen = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (s_listen < 0) { snprintf(err, errlen, "socket: %s", strerror(errno)); return -1; }
    int one = 1;
    setsockopt(s_listen, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = {
        .sin_family = AF_INET,
        .sin_port = htons((uint16_t)port),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(s_listen, (struct sockaddr *)&a, sizeof a) < 0 || listen(s_listen, 2) < 0) {
        snprintf(err, errlen, "포트 %d를 열 수 없습니다: %s", port, strerror(errno));
        close(s_listen);
        s_listen = -1;
        return -1;
    }
    int fl = fcntl(s_listen, F_GETFL);
    if (fl < 0 || fcntl(s_listen, F_SETFL, fl | O_NONBLOCK) < 0) {
        snprintf(err, errlen, "소켓 설정 실패: %s", strerror(errno));
        close(s_listen);
        s_listen = -1;
        return -1;
    }
    s_port = port;
    local_ip(s_addr, sizeof s_addr);
    s_mode = NET_HOST;
    return 0;
}

static void accept_peer(void)
{
    int fd = accept4(s_listen, NULL, NULL, SOCK_CLOEXEC);
    if (fd < 0) return;
    if (set_nonblock(fd) < 0) { close(fd); return; }
    if (s_peer.fd >= 0) {                               /* already two players */
        send_bye(fd, "이미 2명이 플레이 중이에요");
        close(fd);
        return;
    }
    s_peer = (Conn){ .fd = fd, .since = now_ms() };
}

/* ---------- joiner ---------- */

int net_join(const char *addr, char *err, size_t errlen)
{
    char host[128];
    int port = NET_PORT;
    snprintf(host, sizeof host, "%s", addr);
    char *colon = strrchr(host, ':');
    if (colon && strchr(host, ':') == colon) { *colon = 0; port = atoi(colon + 1); }
    char ps[16];
    snprintf(ps, sizeof ps, "%d", port);
    struct addrinfo hints = { .ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM }, *res;
    int gai = getaddrinfo(host, ps, &hints, &res);
    if (gai) { snprintf(err, errlen, "%s: 주소를 찾을 수 없습니다 (%s)", host, gai_strerror(gai)); return -1; }
    int fd = -1;
    for (struct addrinfo *a = res; a && fd < 0; a = a->ai_next) {
        fd = socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC, a->ai_protocol);
        if (fd < 0) continue;
        if (set_nonblock(fd) < 0) { close(fd); fd = -1; continue; }
        if (connect(fd, a->ai_addr, a->ai_addrlen) < 0 && errno != EINPROGRESS) { close(fd); fd = -1; continue; }
        struct pollfd p = { fd, POLLOUT, 0 };             /* wait up to 5 s for the connection */
        int soerr = 0;
        socklen_t sl = sizeof soerr;
        if (poll(&p, 1, 5000) <= 0 || getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &sl) < 0 || soerr) {
            errno = soerr ? soerr : ETIMEDOUT;
            close(fd);
            fd = -1;
        }
    }
    freeaddrinfo(res);
    if (fd < 0) { snprintf(err, errlen, "%s:%d에 접속할 수 없습니다 (%s)", host, port, strerror(errno)); return -1; }
    s_mode = NET_CLIENT;
    s_peer = (Conn){ .fd = fd };
    snprintf(s_addr, sizeof s_addr, "%.80s:%d", host, port);
    Buf w = { .n = 0 };
    put32(&w, MAGIC);
    put16(&w, VERSION);
    if (send_msg(fd, M_HELLO, &w) < 0) { snprintf(err, errlen, "접속이 끊어졌습니다"); return -1; }
    int64_t until = now_ms() + 5000;                    /* wait for WELCOME, LEVEL and the first STATE */
    while (!(s_peer.ready && s_got_level && s_got_state)) {
        int64_t left = until - now_ms();
        struct pollfd p = { s_peer.fd, POLLIN, 0 };
        if (left <= 0 || poll(&p, 1, (int)left) <= 0) {
            snprintf(err, errlen, "호스트가 응답하지 않습니다");
            return -1;
        }
        read_peer();
        if (s_lost[0] || s_peer.fd < 0) {
            snprintf(err, errlen, "%s", s_lost[0] ? s_lost : "접속이 끊어졌습니다");
            return -1;
        }

    }
    return 0;
}

/* ---------- in the loop ---------- */

int net_pollfds(struct pollfd *pf, int max)
{
    int n = 0;
    if (s_listen >= 0 && n < max) pf[n++] = (struct pollfd){ s_listen, POLLIN, 0 };
    if (s_peer.fd >= 0 && n < max) pf[n++] = (struct pollfd){ s_peer.fd, POLLIN, 0 };
    return n;
}

void net_handle(const struct pollfd *pf, int n)
{
    for (int i = 0; i < n; i++) {
        if (!pf[i].revents) continue;
        if (pf[i].fd == s_listen) accept_peer();
        else if (pf[i].fd == s_peer.fd) read_peer();
    }
}

void net_after_tick(void)
{
    if (s_mode == NET_HOST && s_peer.fd >= 0 && !s_peer.ready && now_ms() - s_peer.since > HELLO_WAIT_MS) {
        send_bye(s_peer.fd, "HELLO가 오지 않았어요");     /* so a silent connection cannot hold slot 2 */
        drop_peer("");
        return;
    }
    if (s_peer.fd < 0 || !s_peer.ready) return;
    if (s_mode == NET_HOST) {
        if (g_cur_level != s_sent_level) {
            if (send_level(s_peer.fd) < 0) { drop_peer(""); return; }
            s_sent_level = g_cur_level;
        }
        if (send_state(s_peer.fd, 1) < 0) drop_peer("");
    } else {
        Buf w = { .n = 0 };
        put16(&w, game_local_keys());
        put8(&w, (unsigned)g_pl[g_me].fp);
        putf(&w, g_cam.yaw);
        put8(&w, (unsigned)(g_look_local != 0));
        if (g_look_local) { putf(&w, g_pl[g_me].yaw); putf(&w, g_pl[g_me].pitch); }
        if (send_msg(s_peer.fd, M_INPUT, &w) < 0) drop_peer("호스트와 연결이 끊어졌어요");
    }
}

void net_send_action(int act)
{
    if (s_mode != NET_CLIENT || s_peer.fd < 0) return;
    Buf w = { .n = 0 };
    put8(&w, (unsigned)act);
    if (send_msg(s_peer.fd, M_ACTION, &w) < 0) drop_peer("호스트와 연결이 끊어졌어요");
}

/* host: the room was rebuilt (level files reloaded), send it again even if its number is the same */
void net_level_changed(void) { s_sent_level = -1; }

const char *net_status(void)
{
    if (s_mode == NET_HOST)
        snprintf(s_status, sizeof s_status, "호스트 %s:%d  ·  %s", s_addr, s_port,
                 s_peer.ready ? "2명이 함께 플레이 중" : "2번 플레이어를 기다리는 중");
    else if (s_mode == NET_CLIENT)
        snprintf(s_status, sizeof s_status, "참가 %s  ·  %d번 플레이어", s_addr, g_me + 1);
    else
        return NULL;
    return s_status;
}

void net_close(void)
{
    if (s_peer.fd >= 0) {
        if (s_mode == NET_HOST) send_bye(s_peer.fd, "호스트가 게임을 끝냈어요");
        close(s_peer.fd);
        s_peer.fd = -1;
    }
    if (s_listen >= 0) { close(s_listen); s_listen = -1; }
    /* back to the start state for the next session (started again from the menu) */
    s_mode = NET_OFF;
    s_peer = (Conn){ .fd = -1 };
    s_sent_level = s_last_seq = -1;
    s_got_level = s_got_state = 0;
    s_lost[0] = 0;
}
