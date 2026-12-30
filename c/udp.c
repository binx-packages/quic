/*
  c/udp.c: UDP as QUIC needs it, which the usual calls don't give: many datagrams in one
  go, the network's marks (ECN) on each of them, packets that nobody on the way may cut in
  pieces, and which of this computer's addresses a datagram came to.

  And how much memory there is, which decides how much of it strangers may fill.

  Every function works only with what it's given. Addresses are bytes: two of port, 4 or 16
  of the other side's address, and as many of this side's when the socket was opened with
  `local` (zeros when it isn't known).
*/

#if defined(__APPLE__)
#define __APPLE_USE_RFC_3542 1
#endif
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE 1
#endif

#include "binx.h"

#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/ip.h>
#include <netinet/udp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

#if defined(__linux__)
#ifndef UDP_SEGMENT
#define UDP_SEGMENT 103
#endif
#ifndef UDP_GRO
#define UDP_GRO 104
#endif
#ifndef IP_PMTUDISC_PROBE
#define IP_PMTUDISC_PROBE 3
#endif
#ifndef IPV6_PMTUDISC_PROBE
#define IPV6_PMTUDISC_PROBE 3
#endif
#endif

/* ================================================================ opening */

static int on(int fd, int level, int name) {
    int one = 1;
    return setsockopt(fd, level, name, &one, sizeof one);
}

static void common(int fd, bool v6) {
    (void)on(fd, IPPROTO_IP, IP_RECVTOS);
#if defined(__linux__)
    int probe = IP_PMTUDISC_PROBE;
    (void)setsockopt(fd, IPPROTO_IP, IP_MTU_DISCOVER, &probe, sizeof probe);
    (void)on(fd, IPPROTO_UDP, UDP_GRO);
#elif defined(IP_DONTFRAG)
    (void)on(fd, IPPROTO_IP, IP_DONTFRAG);
#endif
    if (v6) {
        (void)on(fd, IPPROTO_IPV6, IPV6_RECVTCLASS);
#if defined(__linux__)
        int probe6 = IPV6_PMTUDISC_PROBE;
        (void)setsockopt(fd, IPPROTO_IPV6, IPV6_MTU_DISCOVER, &probe6, sizeof probe6);
#elif defined(IPV6_DONTFRAG)
        (void)on(fd, IPPROTO_IPV6, IPV6_DONTFRAG);
#endif
    }
}

/*
  A socket at `host` (4 or 16 bytes; empty: every address, both kinds) and `port`. Gives its
  number, or minus errno. `local` also asks for the address that each datagram came to.
*/
int64_t quic_udp_open(binx_bytes host, int64_t port, bool local, int64_t buffer, bool share) {
    struct sockaddr_storage at;
    socklen_t size;
    memset(&at, 0, sizeof at);
    bool v6 = host.len != 4;
    if (v6) {
        struct sockaddr_in6 *a = (struct sockaddr_in6 *)&at;
        a->sin6_family = AF_INET6;
        a->sin6_port = htons((uint16_t)port);
        if (host.len == 16) memcpy(&a->sin6_addr, host.data, 16);
        size = sizeof *a;
    } else {
        struct sockaddr_in *a = (struct sockaddr_in *)&at;
        a->sin_family = AF_INET;
        a->sin_port = htons((uint16_t)port);
        memcpy(&a->sin_addr, host.data, 4);
        size = sizeof *a;
    }

    int fd = socket(v6 ? AF_INET6 : AF_INET, SOCK_DGRAM, 0);
    if (fd < 0 && v6 && host.len == 0) {
        /* A computer without IPv6. */
        uint8_t any[4] = {0, 0, 0, 0};
        binx_bytes four = {any, 4};
        return quic_udp_open(four, port, local, buffer, share);
    }
    if (fd < 0) return -errno;

    if (v6) {
        int only = host.len == 16;
        (void)setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &only, sizeof only);
    }
    common(fd, v6);
    if (local) {
#if defined(IP_PKTINFO)
        (void)on(fd, IPPROTO_IP, IP_PKTINFO);
#endif
        if (v6) (void)on(fd, IPPROTO_IPV6, IPV6_RECVPKTINFO);
    }
#if defined(SO_REUSEPORT)
    if (share) (void)on(fd, SOL_SOCKET, SO_REUSEPORT);
#endif
    if (buffer > 0) {
        int bytes = (int)buffer;
        (void)setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &bytes, sizeof bytes);
        (void)setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &bytes, sizeof bytes);
    }

    (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
    (void)fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    if (bind(fd, (struct sockaddr *)&at, size) != 0) {
        int why = errno;
        close(fd);
        return -why;
    }
    return fd;
}

int64_t quic_udp_port(int64_t fd) {
    struct sockaddr_storage at;
    socklen_t size = sizeof at;
    if (getsockname((int)fd, (struct sockaddr *)&at, &size) != 0) return 0;
    if (at.ss_family == AF_INET6) return ntohs(((struct sockaddr_in6 *)&at)->sin6_port);
    return ntohs(((struct sockaddr_in *)&at)->sin_port);
}

/*
  macOS looks up the way and its rules again for each datagram of a socket that may send
  anywhere, which can take many times as long as sending it. A socket with only one other
  side is tied to it. What each number is: 0 never tied, 1 tied, 2 untied for good.
*/
#if defined(__APPLE__)
#include <stdatomic.h>
#define TIES 65536
static _Atomic uint8_t ties[TIES];

static bool is_tied(int fd) {
    return fd >= 0 && fd < TIES && atomic_load_explicit(&ties[fd], memory_order_acquire) == 1;
}

/* The answer of the system is an error also when it worked. An address that the socket
   was bound to is forgotten by this, its port isn't. */
static void untie(int fd) {
    struct sockaddr_storage none;
    memset(&none, 0, sizeof none);
    none.ss_family = AF_UNSPEC;
    none.ss_len = sizeof(struct sockaddr_in6);
    atomic_store_explicit(&ties[fd], 2, memory_order_release);
    (void)connect(fd, (struct sockaddr *)&none, sizeof(struct sockaddr_in6));
}

/* Whether the other side is who this socket is tied to. */
static bool same(int fd, const struct sockaddr_storage *name) {
    struct sockaddr_storage peer;
    socklen_t len = sizeof peer;
    memset(&peer, 0, sizeof peer);
    if (getpeername(fd, (struct sockaddr *)&peer, &len) != 0 || peer.ss_family != name->ss_family) return false;
    if (peer.ss_family == AF_INET6) {
        const struct sockaddr_in6 *a = (const struct sockaddr_in6 *)&peer, *b = (const struct sockaddr_in6 *)name;
        return a->sin6_port == b->sin6_port && memcmp(&a->sin6_addr, &b->sin6_addr, 16) == 0;
    }
    const struct sockaddr_in *a = (const struct sockaddr_in *)&peer, *b = (const struct sockaddr_in *)name;
    return a->sin_port == b->sin_port && a->sin_addr.s_addr == b->sin_addr.s_addr;
}
#endif

/* Only when nobody uses the number any more: the system gives it to the next one. */
void quic_udp_close(int64_t fd) {
#if defined(__APPLE__)
    if (fd >= 0 && fd < TIES) atomic_store_explicit(&ties[fd], 0, memory_order_release);
#endif
    (void)close((int)fd);
}

/* ================================================================ receiving */

#define MESSAGES 32
#define ROOM 9216
#define LARGEST 65536
#define CONTROL 256

#if defined(__APPLE__)
/* The system's own way for many datagrams at once. It isn't in the headers: used only when
   the program asks for it. */
struct msghdr_x {
    void *msg_name;
    socklen_t msg_namelen;
    struct iovec *msg_iov;
    int msg_iovlen;
    void *msg_control;
    socklen_t msg_controllen;
    int msg_flags;
    size_t msg_datalen;
};
extern ssize_t recvmsg_x(int s, const struct msghdr_x *msgp, u_int cnt, int flags);
extern ssize_t sendmsg_x(int s, const struct msghdr_x *msgp, u_int cnt, int flags);
#endif

struct seen {
    uint8_t here[16];
    int here_len;
    uint8_t mark;
    uint16_t segment;
};

static void look(struct msghdr *m, struct seen *s) {
    memset(s, 0, sizeof *s);
    for (struct cmsghdr *c = CMSG_FIRSTHDR(m); c != NULL; c = CMSG_NXTHDR(m, c)) {
        if (c->cmsg_level == IPPROTO_IP) {
            if (c->cmsg_type == IP_TOS
#if defined(IP_RECVTOS)
                || c->cmsg_type == IP_RECVTOS
#endif
            ) {
                s->mark = *(uint8_t *)CMSG_DATA(c) & 3;
            }
#if defined(IP_PKTINFO)
            if (c->cmsg_type == IP_PKTINFO) {
                struct in_pktinfo info;
                memcpy(&info, CMSG_DATA(c), sizeof info);
                memcpy(s->here, &info.ipi_addr, 4);
                s->here_len = 4;
            }
#endif
        } else if (c->cmsg_level == IPPROTO_IPV6) {
            if (c->cmsg_type == IPV6_TCLASS) {
                int tclass;
                memcpy(&tclass, CMSG_DATA(c), sizeof tclass);
                s->mark = (uint8_t)(tclass & 3);
            }
            if (c->cmsg_type == IPV6_PKTINFO) {
                struct in6_pktinfo info;
                memcpy(&info, CMSG_DATA(c), sizeof info);
                memcpy(s->here, &info.ipi6_addr, 16);
                s->here_len = 16;
            }
        }
#if defined(__linux__)
        else if (c->cmsg_level == IPPROTO_UDP && c->cmsg_type == UDP_GRO) {
            int size;
            memcpy(&size, CMSG_DATA(c), sizeof size);
            s->segment = (uint16_t)size;
        }
#endif
    }
}

/* IPv4 addresses come to a socket of both kinds as ::ffff:a.b.c.d. */
static bool is_mapped(const uint8_t *a) {
    static const uint8_t head[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
    return memcmp(a, head, 12) == 0;
}

/*
  One record: the length of its data (4 bytes), the size of each datagram in it when there
  are several (2), the mark, the length of the address, the address and the data.
*/
static size_t record(uint8_t *out, const struct sockaddr_storage *from, struct seen *s, const uint8_t *data, size_t len, bool local) {
    const uint8_t *host;
    uint16_t port;
    size_t host_len;
    if (from->ss_family == AF_INET6) {
        const struct sockaddr_in6 *a = (const struct sockaddr_in6 *)from;
        port = a->sin6_port;
        host = (const uint8_t *)&a->sin6_addr;
        host_len = 16;
        if (is_mapped(host)) {
            host += 12;
            host_len = 4;
        }
    } else {
        const struct sockaddr_in *a = (const struct sockaddr_in *)from;
        port = a->sin_port;
        host = (const uint8_t *)&a->sin_addr;
        host_len = 4;
    }

    uint8_t *p = out;
    *p++ = (uint8_t)(len >> 24);
    *p++ = (uint8_t)(len >> 16);
    *p++ = (uint8_t)(len >> 8);
    *p++ = (uint8_t)len;
    *p++ = (uint8_t)(s->segment >> 8);
    *p++ = (uint8_t)s->segment;
    *p++ = s->mark;
    *p++ = (uint8_t)(2 + host_len * (local ? 2 : 1));
    memcpy(p, &port, 2);
    p += 2;
    memcpy(p, host, host_len);
    p += host_len;
    if (local) {
        const uint8_t *here = s->here;
        size_t here_len = (size_t)s->here_len;
        if (here_len == 16 && host_len == 4 && is_mapped(here)) {
            here += 12;
            here_len = 4;
        }
        if (here_len == host_len) memcpy(p, here, host_len);
        else memset(p, 0, host_len);
        p += host_len;
    }
    memcpy(p, data, len);
    return (size_t)(p - out) + len;
}

/*
  Each thread's own room for what it receives, which it keeps. Not a `__thread` array: Linux
  takes those from the stack of every thread, also of those that never receive anything, and
  refuses to start one whose stack is smaller.
*/
static uint8_t *room(size_t size) {
    static __thread uint8_t *kept;
    if (kept == NULL) kept = malloc(size);
    if (kept == NULL) {
        fprintf(stderr, "quic: no memory left to receive with\n");
        abort();
    }
    return kept;
}

/* The datagrams that wait, as records; none when there are none. `fast` uses the system's
   own way for many at once, where it has one that isn't public. */
binx_result quic_udp_receive(int64_t fd, bool local, bool fast) {
#if defined(__linux__)
    /* With GRO one message may hold 64 KB of datagrams of one size. */
    enum { COUNT = 8, SIZE = 65536 };
    uint8_t(*buffers)[SIZE] = (uint8_t(*)[SIZE])room(COUNT * SIZE + COUNT * (SIZE + 64));
    uint8_t *out = buffers[COUNT];
    struct sockaddr_storage names[COUNT];
    uint8_t controls[COUNT][CONTROL];
    struct iovec parts[COUNT];
    struct mmsghdr all[COUNT];
    memset(all, 0, sizeof all);
    for (int i = 0; i < COUNT; i++) {
        parts[i].iov_base = buffers[i];
        parts[i].iov_len = SIZE;
        all[i].msg_hdr.msg_name = &names[i];
        all[i].msg_hdr.msg_namelen = sizeof names[i];
        all[i].msg_hdr.msg_iov = &parts[i];
        all[i].msg_hdr.msg_iovlen = 1;
        all[i].msg_hdr.msg_control = controls[i];
        all[i].msg_hdr.msg_controllen = CONTROL;
    }
    int got = recvmmsg((int)fd, all, COUNT, MSG_DONTWAIT, NULL);
    if (got <= 0) return binx_none();
    size_t total = 0;
    for (int i = 0; i < got; i++) {
        struct seen s;
        look(&all[i].msg_hdr, &s);
        total += record(out + total, &names[i], &s, buffers[i], all[i].msg_len, local);
    }
    (void)fast;
    return binx_give(out, total);
#else
    uint8_t(*buffers)[ROOM] = (uint8_t(*)[ROOM])room(MESSAGES * ROOM + MESSAGES * (ROOM + 64) + LARGEST);
    uint8_t *out = buffers[MESSAGES];
    struct sockaddr_storage names[MESSAGES];
    size_t total = 0;

    (void)fast;
#if defined(__APPLE__)
    if (fast) {
        uint8_t controls[MESSAGES][CONTROL];
        struct iovec parts[MESSAGES];
        struct msghdr_x all[MESSAGES];
        memset(all, 0, sizeof all);
        for (int i = 0; i < MESSAGES; i++) {
            parts[i].iov_base = buffers[i];
            parts[i].iov_len = ROOM;
            all[i].msg_name = &names[i];
            all[i].msg_namelen = sizeof names[i];
            all[i].msg_iov = &parts[i];
            all[i].msg_iovlen = 1;
            all[i].msg_control = controls[i];
            all[i].msg_controllen = CONTROL;
        }
        ssize_t got = recvmsg_x((int)fd, all, MESSAGES, 0);
        if (got <= 0) return binx_none();
        for (ssize_t i = 0; i < got; i++) {
            struct msghdr m;
            struct seen s;
            memset(&m, 0, sizeof m);
            m.msg_control = controls[i];
            m.msg_controllen = all[i].msg_controllen;
            look(&m, &s);
            total += record(out + total, &names[i], &s, buffers[i], all[i].msg_datalen, local);
        }
        return binx_give(out, total);
    }
#endif

    /* So much that one more always fits. */
    for (int i = 0; i < MESSAGES && total < MESSAGES * ROOM; i++) {
        uint8_t control[CONTROL];
        struct iovec part = {buffers, LARGEST};
        struct msghdr m;
        memset(&m, 0, sizeof m);
        m.msg_name = &names[0];
        m.msg_namelen = sizeof names[0];
        m.msg_iov = &part;
        m.msg_iovlen = 1;
        m.msg_control = control;
        m.msg_controllen = sizeof control;
        ssize_t got = recvmsg((int)fd, &m, 0);
        if (got < 0) break;
        struct seen s;
        look(&m, &s);
        total += record(out + total, &names[0], &s, (uint8_t *)buffers, (size_t)got, local);
    }
    return total == 0 ? binx_none() : binx_give(out, total);
#endif
}

/* ================================================================ sending */

static void put(struct msghdr *m, struct cmsghdr **c, int level, int type, const void *data, size_t len) {
    struct cmsghdr *at = *c == NULL ? CMSG_FIRSTHDR(m) : CMSG_NXTHDR(m, *c);
    at->cmsg_level = level;
    at->cmsg_type = type;
    at->cmsg_len = CMSG_LEN(len);
    memcpy(CMSG_DATA(at), data, len);
    *c = at;
}

/* The address for a socket of this kind, and what goes with the datagrams. Gives the
   length of the latter. */
static size_t prepare(int fd, binx_bytes to, int64_t mark, int64_t segment, struct sockaddr_storage *name, socklen_t *name_len, uint8_t *control) {
    struct sockaddr_storage mine;
    socklen_t mine_len = sizeof mine;
    memset(&mine, 0, sizeof mine);
    (void)getsockname(fd, (struct sockaddr *)&mine, &mine_len);
    bool six = mine.ss_family == AF_INET6;
    size_t host_len = to.len == 18 || to.len == 34 ? 16 : 4;
    bool local = to.len == 2 + 2 * host_len;
    const uint8_t *host = to.data + 2;
    const uint8_t *here = host + host_len;
    static const uint8_t zeros[16];
    bool from_here = local && memcmp(here, zeros, host_len) != 0;

    memset(name, 0, sizeof *name);
    if (six) {
        struct sockaddr_in6 *a = (struct sockaddr_in6 *)name;
        a->sin6_family = AF_INET6;
        memcpy(&a->sin6_port, to.data, 2);
        uint8_t *at = (uint8_t *)&a->sin6_addr;
        if (host_len == 16) {
            memcpy(at, host, 16);
        } else {
            at[10] = 0xff;
            at[11] = 0xff;
            memcpy(at + 12, host, 4);
        }
        *name_len = sizeof *a;
    } else {
        struct sockaddr_in *a = (struct sockaddr_in *)name;
        a->sin_family = AF_INET;
        memcpy(&a->sin_port, to.data, 2);
        memcpy(&a->sin_addr, host, 4);
        *name_len = sizeof *a;
    }

    struct msghdr m;
    memset(&m, 0, sizeof m);
    memset(control, 0, CONTROL);
    m.msg_control = control;
    m.msg_controllen = CONTROL;
    struct cmsghdr *c = NULL;
    size_t used = 0;
    if (mark > 0) {
        int tos = (int)mark;
        if (host_len == 16) put(&m, &c, IPPROTO_IPV6, IPV6_TCLASS, &tos, sizeof tos);
#if defined(__APPLE__)
        /* An IPv4 address on a socket of both kinds takes IPv6's way here. */
        else if (six) put(&m, &c, IPPROTO_IPV6, IPV6_TCLASS, &tos, sizeof tos);
#endif
        else put(&m, &c, IPPROTO_IP, IP_TOS, &tos, sizeof tos);
        used += CMSG_SPACE(sizeof tos);
    }
    if (from_here) {
        if (host_len == 16) {
            struct in6_pktinfo info;
            memset(&info, 0, sizeof info);
            memcpy(&info.ipi6_addr, here, 16);
            put(&m, &c, IPPROTO_IPV6, IPV6_PKTINFO, &info, sizeof info);
            used += CMSG_SPACE(sizeof info);
        }
#if defined(IP_PKTINFO)
        else if (!six) {
            struct in_pktinfo info;
            memset(&info, 0, sizeof info);
#if defined(__linux__) || defined(__APPLE__)
            memcpy(&info.ipi_spec_dst, here, 4);
#endif
            put(&m, &c, IPPROTO_IP, IP_PKTINFO, &info, sizeof info);
            used += CMSG_SPACE(sizeof info);
        }
#endif
    }
#if defined(__linux__)
    if (segment > 0) {
        uint16_t size = (uint16_t)segment;
        put(&m, &c, IPPROTO_UDP, UDP_SEGMENT, &size, sizeof size);
        used += CMSG_SPACE(sizeof size);
    }
#else
    (void)segment;
#endif
    return used;
}

/* Ties a socket that never was to one other side, where that helps. From then on only what
   comes from there reaches it. The first datagram for somebody else unties it. */
bool quic_udp_tie(int64_t fd, binx_bytes to) {
#if defined(__APPLE__)
    struct sockaddr_storage name;
    socklen_t name_len = 0;
    uint8_t control[CONTROL] __attribute__((aligned(8)));
    if (to.len < 6 || fd < 0 || fd >= TIES || atomic_load(&ties[fd]) != 0) return false;
    (void)prepare((int)fd, to, 0, 0, &name, &name_len, control);
    if (connect((int)fd, (struct sockaddr *)&name, name_len) != 0) return false;
    atomic_store_explicit(&ties[fd], 1, memory_order_release);
    return true;
#else
    (void)fd;
    (void)to;
    return false;
#endif
}

/*
  Sends `data` as datagrams of `size` bytes, the last one maybe shorter. Gives how many
  bytes left: fewer when the system has no room now. One that can't be sent (too large for
  the line, or nobody there) counts as sent: it's lost, as it could be on the way.
*/
int64_t quic_udp_send(int64_t fd, binx_bytes to, binx_bytes data, int64_t size, int64_t mark, bool fast) {
    struct sockaddr_storage name;
    socklen_t name_len = 0;
    uint8_t control[CONTROL] __attribute__((aligned(8)));
    if (to.len < 6 || size <= 0) return -EINVAL;
    size_t used = prepare((int)fd, to, mark, 0, &name, &name_len, control);
    size_t at = 0;
    void *who = &name;
    (void)fast;
#if defined(__APPLE__)
    bool tied = is_tied((int)fd);
    if (tied && !same((int)fd, &name)) {
        untie((int)fd);
        tied = false;
    }
    if (tied) {
        who = NULL;
        name_len = 0;
    }
#endif

#if defined(__linux__)
    static __thread bool no_segments;
    if (data.len > (size_t)size && !no_segments) {
        uint8_t more[CONTROL] __attribute__((aligned(8)));
        size_t more_used = prepare((int)fd, to, mark, size, &name, &name_len, more);
        struct iovec part = {(void *)data.data, data.len};
        struct msghdr m;
        memset(&m, 0, sizeof m);
        m.msg_name = &name;
        m.msg_namelen = name_len;
        m.msg_iov = &part;
        m.msg_iovlen = 1;
        m.msg_control = more;
        m.msg_controllen = more_used;
        ssize_t sent = sendmsg((int)fd, &m, 0);
        if (sent >= 0) return (int64_t)data.len;
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS) return 0;
        /* A network card or a kernel without it: one by one from now on. */
        if (errno == EIO || errno == EINVAL) no_segments = true;
    }
#endif

#if defined(__APPLE__)
    if (fast && data.len > (size_t)size) {
        struct iovec parts[64];
        struct msghdr_x all[64];
        while (at < data.len) {
            unsigned count = 0;
            size_t from = at;
            memset(all, 0, sizeof all);
            while (count < 64 && from < data.len) {
                size_t len = data.len - from < (size_t)size ? data.len - from : (size_t)size;
                parts[count].iov_base = (void *)(data.data + from);
                parts[count].iov_len = len;
                all[count].msg_name = who;
                all[count].msg_namelen = name_len;
                all[count].msg_iov = &parts[count];
                all[count].msg_iovlen = 1;
                all[count].msg_control = used > 0 ? control : NULL;
                all[count].msg_controllen = (socklen_t)used;
                from += len;
                count++;
            }
            ssize_t sent = sendmsg_x((int)fd, all, count, 0);
            if (sent < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS) return (int64_t)at;
                if (errno == EINTR) continue;
                break;
            }
            for (ssize_t i = 0; i < sent; i++) at += parts[i].iov_len;
        }
    }
#endif

    while (at < data.len) {
        size_t len = data.len - at < (size_t)size ? data.len - at : (size_t)size;
        struct iovec part = {(void *)(data.data + at), len};
        struct msghdr m;
        memset(&m, 0, sizeof m);
        m.msg_name = who;
        m.msg_namelen = name_len;
        m.msg_iov = &part;
        m.msg_iovlen = 1;
        m.msg_control = used > 0 ? control : NULL;
        m.msg_controllen = (socklen_t)used;
        if (sendmsg((int)fd, &m, 0) < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS) return (int64_t)at;
#if defined(__APPLE__)
            /* Nobody listened there a moment ago, or it's too large: lost. Anything else may
               come from the tie, as when the computer moved to another network. */
            if (tied && errno != ECONNREFUSED && errno != EMSGSIZE) {
                untie((int)fd);
                return at + quic_udp_send(fd, to, (binx_bytes){(uint8_t *)data.data + at, data.len - at}, size, mark, fast);
            }
#endif
        }
        at += len;
    }
    return (int64_t)at;
}

/* Bytes of memory that the machine has, 0 when the system doesn't say. */
int64_t quic_memory(void) {
    int64_t pages = sysconf(_SC_PHYS_PAGES), size = sysconf(_SC_PAGESIZE);
    return pages > 0 && size > 0 && pages < INT64_MAX / size ? pages * size : 0;
}

/* The number in a file of Linux that holds a limit: 0 when there's no such file or no limit
   in it ("max"), -1 when this program may not read it. */
int64_t quic_memory_limit(binx_bytes path) {
    char name[256], text[32];
    if (path.len >= sizeof name) return 0;
    memcpy(name, path.data, path.len);
    name[path.len] = 0;
    int fd = open(name, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return errno == EACCES || errno == EPERM ? -1 : 0;
    ssize_t n = read(fd, text, sizeof text - 1);
    close(fd);
    if (n <= 0) return 0;
    text[n] = 0;
    long long limit = strtoll(text, NULL, 10);
    return limit > 0 ? limit : 0;
}
