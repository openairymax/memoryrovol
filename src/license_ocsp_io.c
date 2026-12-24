/* SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0 */
/**
 * @file license_ocsp_io.c
 * @brief MemoryRovol 吊销端点网络传输：HTTPS 校验、超时与有界响应读取。
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 只接受 https://（回环允许 http:// 用于离线网关/测试）；连接、TLS 握手与
 * 读写受 AIRY_OCSP_TIMEOUT_SEC 总截止时间约束，响应大小受调用方缓冲区限制。
 */

#include "license_internal.h"

#include "memory_compat.h"
#include "string_compat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#define ocsp_close closesocket
typedef SOCKET ocsp_fd_t;
#define OCSP_BAD_FD INVALID_SOCKET
#else
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#define ocsp_close close
typedef int ocsp_fd_t;
#define OCSP_BAD_FD (-1)
#endif

#ifdef AIRY_USE_OPENSSL
#include <openssl/err.h>
#include <openssl/ssl.h>
typedef BIO ocsp_bio_t;
#else
typedef void ocsp_bio_t;
#endif

#define OCSP_RESP_CAP 8192
#define OCSP_HOST_CAP 256
#define OCSP_PATH_CAP 512

typedef struct
{
    int  tls;
    char host[OCSP_HOST_CAP];
    char port[8];
    char path[OCSP_PATH_CAP];
} ocsp_url_t;

static int ocsp_is_local(const char *host)
{
    return strcmp(host, "localhost") == 0 || strcmp(host, "127.0.0.1") == 0 ||
           strcmp(host, "::1") == 0 || strcmp(host, "[::1]") == 0;
}

/* 解析 scheme://host[:port][/path]；拒绝 userinfo、控制字符与片段。 */
static int ocsp_url_parse(const char *url, ocsp_url_t *u)
{
    if (!url || !u || !url[0])
        return AIRY_EINVAL;
    AIRY_MEMSET(u, 0, sizeof(*u));

    const char *p;
    if (strncmp(url, "https://", 8) == 0) {
        u->tls = 1;
        p = url + 8;
    } else if (strncmp(url, "http://", 7) == 0) {
        u->tls = 0;
        p = url + 7;
    } else {
        return AIRY_EINVAL;
    }

    const char *host_start = p;
    if (*p == '[') {
        const char *end = strchr(p, ']');
        if (!end)
            return AIRY_EINVAL;
        p = end + 1;
    } else {
        while (*p && *p != ':' && *p != '/' && *p != '?' && *p != '#')
            p++;
    }
    size_t hlen = (size_t)(p - host_start);
    if (hlen == 0 || hlen >= sizeof(u->host))
        return AIRY_EINVAL;
    AIRY_MEMCPY(u->host, host_start, hlen);
    u->host[hlen] = '\0';

    if (!u->tls && !ocsp_is_local(u->host))
        return AIRY_EINVAL;

    const char *port_start = u->tls ? "443" : "80";
    size_t plen = strlen(port_start);
    if (*p == ':') {
        p++;
        port_start = p;
        while (*p >= '0' && *p <= '9')
            p++;
        plen = (size_t)(p - port_start);
        if (plen == 0 || plen >= sizeof(u->port))
            return AIRY_EINVAL;
    }
    AIRY_MEMCPY(u->port, port_start, plen);
    u->port[plen] = '\0';

    if (*p == '?' || *p == '#')
        return AIRY_EINVAL;
    if (*p == '\0') {
        u->path[0] = '/';
        u->path[1] = '\0';
        return 0;
    }
    if (*p != '/')
        return AIRY_EINVAL;
    for (const char *q = p; *q; ++q) {
        unsigned char c = (unsigned char)*q;
        if (c <= 0x20 || c == 0x7f || c == '#')
            return AIRY_EINVAL;
    }
    if (strlen(p) >= sizeof(u->path))
        return AIRY_EINVAL;
    AIRY_MEMCPY(u->path, p, strlen(p) + 1);
    return 0;
}

static uint64_t ocsp_now_ms(void)
{
#ifdef _WIN32
    return (uint64_t)GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
#endif
}

static int ocsp_wait_fd(ocsp_fd_t fd, int want_write, uint64_t deadline)
{
    for (;;) {
        uint64_t now = ocsp_now_ms();
        if (now >= deadline)
            return -1;
        int left = (int)(deadline - now);
#ifndef _WIN32
        struct pollfd pfd = {.fd = fd, .events = (short)(want_write ? POLLOUT : POLLIN)};
        int rc = poll(&pfd, 1, left);
        if (rc > 0) {
            if (pfd.revents & POLLNVAL)
                return -1;
            if (want_write)
                return (pfd.revents & (POLLERR | POLLHUP)) ? -1 : 0;
            if (pfd.revents & (POLLIN | POLLHUP))
                return 0;
            return (pfd.revents & POLLERR) ? -1 : 0;
        }
        if (rc < 0 && errno == EINTR)
            continue;
        if (rc <= 0)
            return -1;
#else
        fd_set set;
        FD_ZERO(&set);
        FD_SET(fd, &set);
        struct timeval tv = {.tv_sec = left / 1000, .tv_usec = (left % 1000) * 1000};
        int rc = select(0, want_write ? NULL : &set, want_write ? &set : NULL, NULL, &tv);
        if (rc > 0)
            return 0;
        if (rc == 0 || rc == SOCKET_ERROR)
            return -1;
#endif
    }
}

#ifndef _WIN32
static int ocsp_nonblock(ocsp_fd_t fd, int on)
{
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0)
        return -1;
    return fcntl(fd, F_SETFL, on ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK));
}
#else
static int ocsp_nonblock(ocsp_fd_t fd, int on)
{
    u_long mode = on ? 1UL : 0UL;
    return ioctlsocket(fd, FIONBIO, &mode) == 0 ? 0 : -1;
}
#endif

static ocsp_fd_t ocsp_tcp_open(const ocsp_url_t *u, uint64_t deadline)
{
    char port[8];
    AIRY_MEMCPY(port, u->port, sizeof(port));
    char host[OCSP_HOST_CAP];
    AIRY_MEMCPY(host, u->host, sizeof(host));
    if (host[0] == '[') {
        size_t n = strlen(host);
        if (n < 3)
            return OCSP_BAD_FD;
        for (size_t i = 0; i + 2 < n; i++)
            host[i] = host[i + 1];
        host[n - 2] = '\0';
    }

    struct addrinfo hints;
    AIRY_MEMSET(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = NULL;
    if (getaddrinfo(host, port, &hints, &res) != 0 || !res)
        return OCSP_BAD_FD;

    ocsp_fd_t fd = OCSP_BAD_FD;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        ocsp_fd_t s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == OCSP_BAD_FD)
            continue;
        if (ocsp_nonblock(s, 1) != 0) {
            ocsp_close(s);
            continue;
        }
        int rc = connect(s, ai->ai_addr, ai->ai_addrlen);
        if (rc != 0) {
#ifndef _WIN32
            int in_progress = (errno == EINPROGRESS);
#else
            int in_progress = (WSAGetLastError() == WSAEWOULDBLOCK);
#endif
            if (in_progress && ocsp_wait_fd(s, 1, deadline) == 0) {
                int err = 0;
#ifndef _WIN32
                socklen_t len = sizeof(err);
#else
                int len = sizeof(err);
#endif
                if (getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&err, &len) == 0 && err == 0)
                    rc = 0;
            }
        }
        if (rc == 0) {
            fd = s;
            break;
        }
        ocsp_close(s);
    }
    freeaddrinfo(res);
    return fd;
}

#ifdef AIRY_USE_OPENSSL
static ocsp_bio_t *ocsp_tls_open(const ocsp_url_t *u, uint64_t deadline, ocsp_fd_t *out_fd)
{
    SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
    if (!ctx)
        return NULL;
    if (SSL_CTX_set_default_verify_paths(ctx) != 1) {
        SSL_CTX_free(ctx);
        return NULL;
    }
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
    BIO *bio = BIO_new_ssl_connect(ctx);
    SSL_CTX_free(ctx);
    if (!bio)
        return NULL;

    SSL *ssl = NULL;
    BIO_get_ssl(bio, &ssl);
    if (!ssl) {
        BIO_free_all(bio);
        return NULL;
    }
    char host[OCSP_HOST_CAP];
    AIRY_MEMCPY(host, u->host, sizeof(host));
    if (host[0] == '[') {
        size_t n = strlen(host);
        if (n < 3) {
            BIO_free_all(bio);
            return NULL;
        }
        for (size_t i = 0; i + 2 < n; i++)
            host[i] = host[i + 1];
        host[n - 2] = '\0';
    }
    (void)SSL_set_tlsext_host_name(ssl, host);
    if (SSL_set1_host(ssl, host) != 1) {
        BIO_free_all(bio);
        return NULL;
    }
    (void)BIO_set_conn_hostname(bio, host);
    (void)BIO_set_conn_port(bio, u->port);
    BIO_set_nbio(bio, 1);
    for (;;) {
        int rc = BIO_do_connect(bio);
        if (rc > 0)
            break;
        int want_write = BIO_should_write(bio) ? 1 : 0;
        if (!BIO_should_retry(bio)) {
            BIO_free_all(bio);
            return NULL;
        }
        int fd = (int)OCSP_BAD_FD;
        if (BIO_get_fd(bio, &fd) < 0 || fd < 0) {
            BIO_free_all(bio);
            return NULL;
        }
        if (ocsp_wait_fd((ocsp_fd_t)fd, want_write, deadline) != 0) {
            BIO_free_all(bio);
            return NULL;
        }
    }
    int fd = (int)OCSP_BAD_FD;
    if (BIO_get_fd(bio, &fd) < 0 || fd < 0) {
        BIO_free_all(bio);
        return NULL;
    }
    *out_fd = (ocsp_fd_t)fd;
    return bio;
}
#endif

static int ocsp_send_all(ocsp_bio_t *bio, ocsp_fd_t fd, const char *data, size_t len,
                         uint64_t deadline)
{
    (void)bio;
    size_t off = 0;
    while (off < len) {
#ifdef AIRY_USE_OPENSSL
        if (bio) {
            int n = BIO_write(bio, data + off, (int)(len - off));
            if (n > 0) {
                off += (size_t)n;
                continue;
            }
            if (!BIO_should_retry(bio))
                return -1;
            int want_write = BIO_should_write(bio) ? 1 : 0;
            if (ocsp_wait_fd(fd, want_write, deadline) != 0)
                return -1;
            continue;
        }
#endif
        int n = (int)send(fd, data + off, (int)(len - off), 0);
        if (n > 0) {
            off += (size_t)n;
            continue;
        }
#ifndef _WIN32
        if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
            if (ocsp_wait_fd(fd, 1, deadline) == 0)
                continue;
        }
#else
        if (n == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) {
            if (ocsp_wait_fd(fd, 1, deadline) == 0)
                continue;
        }
#endif
        return -1;
    }
    return 0;
}

static int ocsp_read_all(ocsp_bio_t *bio, ocsp_fd_t fd, char *buf, size_t cap, size_t *out_len,
                         uint64_t deadline)
{
    (void)bio;
    size_t len = 0;
    while (len + 1 < cap) {
#ifdef AIRY_USE_OPENSSL
        if (bio) {
            int n = BIO_read(bio, buf + len, (int)(cap - 1 - len));
            if (n > 0) {
                len += (size_t)n;
                continue;
            }
            if (n == 0 || !BIO_should_retry(bio))
                break;
            int want_write = BIO_should_write(bio) ? 1 : 0;
            if (ocsp_wait_fd(fd, want_write, deadline) != 0)
                return -1;
            continue;
        }
#endif
        if (ocsp_wait_fd(fd, 0, deadline) != 0)
            return -1;
        int n = (int)recv(fd, buf + len, (int)(cap - 1 - len), 0);
        if (n > 0) {
            len += (size_t)n;
            continue;
        }
        if (n == 0)
            break;
#ifndef _WIN32
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
            continue;
#else
        if (WSAGetLastError() == WSAEWOULDBLOCK)
            continue;
#endif
        return -1;
    }
    buf[len] = '\0';
    *out_len = len;
    return len > 0 ? 0 : -1;
}
int lic_ocsp_post(const char *url, const char *body, char *resp, size_t cap, size_t *out_len)
{
    if (!url || !body || !resp || !out_len || cap == 0)
        return -1;
    ocsp_url_t u;
    if (ocsp_url_parse(url, &u) != 0)
        return -1;

    char hosthdr[OCSP_HOST_CAP + 16];
    if (strchr(u.host, ':') && u.host[0] != '[')
        snprintf(hosthdr, sizeof(hosthdr), "[%s]:%s", u.host, u.port);
    else
        snprintf(hosthdr, sizeof(hosthdr), "%s:%s", u.host, u.port);

    size_t reqcap = strlen(body) + sizeof(u.path) + sizeof(hosthdr) + 256;
    char *reqbuf = (char *)AIRY_MALLOC(reqcap);
    if (!reqbuf)
        return -1;
    int rlen = snprintf(reqbuf, reqcap,
                        "POST %s HTTP/1.1\r\nHost: %s\r\nContent-Type: application/json\r\n"
                        "Content-Length: %zu\r\nConnection: close\r\n\r\n%s",
                        u.path, hosthdr, strlen(body), body);
    if (rlen <= 0 || (size_t)rlen >= reqcap) {
        AIRY_FREE(reqbuf);
        return -1;
    }

    uint64_t deadline = ocsp_now_ms() + (uint64_t)AIRY_OCSP_TIMEOUT_SEC * 1000ULL;
    ocsp_fd_t fd = OCSP_BAD_FD;
    ocsp_bio_t *bio = NULL;
    if (u.tls) {
#ifdef AIRY_USE_OPENSSL
        bio = ocsp_tls_open(&u, deadline, &fd);
#else
        fd = OCSP_BAD_FD;
#endif
    } else {
        fd = ocsp_tcp_open(&u, deadline);
    }
    if (fd == OCSP_BAD_FD || (u.tls && !bio)) {
        AIRY_FREE(reqbuf);
        return -1;
    }

    int rc = -1;
    if (ocsp_send_all(bio, fd, reqbuf, (size_t)rlen, deadline) == 0 &&
        ocsp_read_all(bio, fd, resp, cap, out_len, deadline) == 0)
        rc = 0;
#ifdef AIRY_USE_OPENSSL
    if (bio)
        BIO_free_all(bio);
    else
        ocsp_close(fd);
#else
    ocsp_close(fd);
#endif
    AIRY_FREE(reqbuf);
    return rc;
}
