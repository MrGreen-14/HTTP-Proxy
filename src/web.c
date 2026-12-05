#include "common.h"
#include <stdarg.h>
#include "parser.h"
#include "headers.h"
#include "intercept.h"
#include "net.h"
#include "web.h"

#define WEB_REQ_MAX    24576
#define WEB_BODY_MAX   8192
#define WEB_HIST_BYTES (512L * 1024L)
#define WEB_UI_MAX     (2L * 1024L * 1024L)

static int web_srv = -1;
static int web_port = 8081;
static char ui_path[512];
static char hist_path[512];

/* ================= buffer care creste singur (pentru JSON) ================= */

typedef struct Buf
{
    char *p;
    size_t len;
    size_t cap;
    int bad;
} Buf;

static void buf_put(Buf *b, const char *s, size_t n)
{
    if (b->bad)
    {
        return;
    }

    if (b->len + n + 1 > b->cap)
    {
        size_t ncap = b->cap ? b->cap : 1024;
        char *np;

        while (b->len + n + 1 > ncap)
        {
            ncap *= 2;
        }

        np = realloc(b->p, ncap);
        if (np == NULL)
        {
            b->bad = 1;
            return;
        }
        b->p = np;
        b->cap = ncap;
    }

    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = '\0';
}

static void buf_str(Buf *b, const char *s)
{
    buf_put(b, s, strlen(s));
}

static void buf_fmt(Buf *b, const char *fmt, ...)
{
    char tmp[256];
    va_list ap;
    int n;

    va_start(ap, fmt);
    n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);

    if (n < 0 || (size_t)n >= sizeof tmp)
    {
        b->bad = 1;
        return;
    }
    buf_put(b, tmp, (size_t)n);
}

/* text intre ghilimele, cu escape de JSON */
static void buf_json(Buf *b, const char *s)
{
    buf_put(b, "\"", 1);

    for (; *s; s++)
    {
        unsigned char c = (unsigned char)*s;

        switch (c)
        {
            case '"':  buf_put(b, "\\\"", 2); break;
            case '\\': buf_put(b, "\\\\", 2); break;
            case '\n': buf_put(b, "\\n", 2);  break;
            case '\r': buf_put(b, "\\r", 2);  break;
            case '\t': buf_put(b, "\\t", 2);  break;
            default:
                if (c < 0x20)
                {
                    buf_fmt(b, "\\u%04x", c);
                }
                else
                {
                    buf_put(b, (const char *)&c, 1);
                }
        }
    }

    buf_put(b, "\"", 1);
}

/* ================= raspunsuri HTTP ================= */

static const char *status_text(int code)
{
    switch (code)
    {
        case 200: return "OK";
        case 204: return "No Content";
        case 400: return "Bad Request";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 409: return "Conflict";
        default:  return "Internal Server Error";
    }
}

static void send_resp(int fd, int code, const char *ctype,
                      const char *body, size_t n, int is_page)
{
    char head[768];
    int h = snprintf(head, sizeof head,
                     "HTTP/1.1 %d %s\r\n"
                     "Content-Type: %s\r\n"
                     "Content-Length: %zu\r\n"
                     "Cache-Control: no-store\r\n"
                     "X-Content-Type-Options: nosniff\r\n"
                     "%s"
                     "Connection: close\r\n"
                     "\r\n",
                     code, status_text(code), ctype, n,
                     is_page ? "Content-Security-Policy: default-src 'none'; "
                               "script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
                               "connect-src 'self'; img-src data:\r\n"
                             : "");

    if (h < 0 || (size_t)h >= sizeof head)
    {
        return;
    }
    if (send_all(fd, head, (size_t)h) < 0)
    {
        return;
    }
    if (n > 0)
    {
        send_all(fd, body, n);
    }
}

static void send_text(int fd, int code, const char *msg)
{
    send_resp(fd, code, "text/plain; charset=utf-8", msg, strlen(msg), 0);
}

static void send_json(int fd, int code, Buf *b)
{
    if (b->bad || b->p == NULL)
    {
        send_text(fd, 500, "Memorie insuficienta\n");
        return;
    }
    send_resp(fd, code, "application/json; charset=utf-8", b->p, b->len, 0);
}

static void send_err(int fd, int code, const char *msg)
{
    char body[256];
    int n = snprintf(body, sizeof body, "{\"ok\":false,\"error\":\"%s\"}", msg);

    if (n < 0 || (size_t)n >= sizeof body)
    {
        send_text(fd, 500, "Eroare\n");
        return;
    }
    send_resp(fd, code, "application/json; charset=utf-8", body, (size_t)n, 0);
}

/* ================= starea interceptarii ca JSON ================= */

static void build_state(Buf *b, const InterceptSnapshot *s)
{
    buf_fmt(b, "{\"on\":%s,\"timeout\":%d,\"waiting\":%d,"
               "\"gen\":%lu,\"seq\":%lu,\"rev\":%lu,\"pending\":",
            s->on ? "true" : "false", TIMEOUT_SEC, s->waiting,
            s->gen, s->seq, s->rev);

    if (!s->has_pending)
    {
        buf_str(b, "null}");
        return;
    }

    buf_str(b, "{\"kind\":");
    buf_json(b, s->kind);
    buf_str(b, ",\"first\":");
    buf_json(b, s->msg.first);
    buf_fmt(b, ",\"body_len\":%lld,\"remaining\":%ld,\"headers\":[",
            s->body_len, s->remaining);

    for (int i = 0; i < s->msg.count; i++)
    {
        if (i > 0)
        {
            buf_str(b, ",");
        }
        buf_str(b, "{\"name\":");
        buf_json(b, s->msg.headers[i].nume);
        buf_str(b, ",\"value\":");
        buf_json(b, s->msg.headers[i].value);
        buf_str(b, "}");
    }

    buf_str(b, "]}}");
}

static void send_state(int fd)
{
    InterceptSnapshot *s = malloc(sizeof *s);
    Buf b = {0};

    if (s == NULL)
    {
        send_text(fd, 500, "Memorie insuficienta\n");
        return;
    }

    intercept_snapshot(s);
    build_state(&b, s);
    free(s);

    send_json(fd, 200, &b);
    free(b.p);
}

/* raspuns dupa o comanda: starea noua daca a mers, altfel eroarea */
static void reply_edit(int fd, int rc)
{
    switch (rc)
    {
        case 0:
            send_state(fd);
            break;
        case -2:
            send_err(fd, 400, "Header invalid (numele nu poate avea spatii sau :, valoarea nu poate avea linii noi)");
            break;
        case -3:
            send_err(fd, 404, "Headerul nu exista");
            break;
        default:
            send_err(fd, 409, "Mesajul nu mai asteapta o decizie (s-a schimbat sau a fost deja trimis)");
    }
}

/* ================= istoricul (ultimele ~512 KB din fisier) ================= */

static void send_history(int fd)
{
    Buf b = {0};
    FILE *f = hist_path[0] ? fopen(hist_path, "rb") : NULL;

    buf_str(&b, "[");

    if (f != NULL)
    {
        long size = -1;

        if (fseek(f, 0, SEEK_END) == 0)
        {
            size = ftell(f);
        }

        if (size > 0)
        {
            long start = size > WEB_HIST_BYTES ? size - WEB_HIST_BYTES : 0;
            size_t want = (size_t)(size - start);
            char *raw = NULL;

            if (fseek(f, start, SEEK_SET) == 0)
            {
                raw = malloc(want + 1);
            }

            if (raw != NULL)
            {
                size_t got = fread(raw, 1, want, f);
                char *p = raw;
                char *stop = raw + got;
                int first = 1;

                /* daca am sarit peste inceputul fisierului, prima linie e taiata */
                if (start > 0)
                {
                    char *nl = memchr(p, '\n', got);

                    p = nl ? nl + 1 : stop;
                }

                while (p < stop)
                {
                    char *nl = memchr(p, '\n', (size_t)(stop - p));

                    /* ultima linie fara \n inca se scrie: o ignoram */
                    if (nl == NULL)
                    {
                        break;
                    }
                    if (nl > p && *p == '{')
                    {
                        if (!first)
                        {
                            buf_str(&b, ",");
                        }
                        buf_put(&b, p, (size_t)(nl - p));
                        first = 0;
                    }
                    p = nl + 1;
                }

                free(raw);
            }
        }

        fclose(f);
    }

    buf_str(&b, "]");
    send_json(fd, 200, &b);
    free(b.p);
}

/* ================= pagina ================= */

static void serve_ui(int fd)
{
    FILE *f = fopen(ui_path, "rb");
    long size = -1;
    char *buf;
    size_t got;

    if (f != NULL && fseek(f, 0, SEEK_END) == 0)
    {
        size = ftell(f);
    }
    if (f == NULL || size < 0 || size > WEB_UI_MAX || fseek(f, 0, SEEK_SET) != 0)
    {
        if (f != NULL)
        {
            fclose(f);
        }
        send_text(fd, 500,
                  "Nu gasesc fisierul interfetei (ui/index.html).\n"
                  "Porneste proxy-ul din folderul proiectului sau seteaza PROXY_UI.\n");
        return;
    }

    buf = malloc((size_t)size + 1);
    if (buf == NULL)
    {
        fclose(f);
        send_text(fd, 500, "Memorie insuficienta\n");
        return;
    }

    got = fread(buf, 1, (size_t)size, f);
    fclose(f);

    send_resp(fd, 200, "text/html; charset=utf-8", buf, got, 1);
    free(buf);
}

/* ================= formulare (application/x-www-form-urlencoded) ================= */

static int hexval(int c)
{
    if (c >= '0' && c <= '9')
    {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f')
    {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F')
    {
        return c - 'A' + 10;
    }
    return -1;
}

static void url_decode(const char *s, size_t n, char *out, size_t cap)
{
    size_t o = 0;

    for (size_t i = 0; i < n && o + 1 < cap; i++)
    {
        if (s[i] == '+')
        {
            out[o++] = ' ';
        }
        else if (s[i] == '%' && i + 2 < n && hexval(s[i + 1]) >= 0 && hexval(s[i + 2]) >= 0)
        {
            out[o++] = (char)(hexval(s[i + 1]) * 16 + hexval(s[i + 2]));
            i += 2;
        }
        else
        {
            out[o++] = s[i];
        }
    }

    out[o] = '\0';
}

/* 0 = gasit, -1 = lipseste */
static int form_get(const char *body, const char *key, char *out, size_t cap)
{
    size_t klen = strlen(key);
    const char *p = body;

    while (*p)
    {
        const char *amp = strchr(p, '&');
        size_t seglen = amp ? (size_t)(amp - p) : strlen(p);

        if (seglen > klen && p[klen] == '=' && strncmp(p, key, klen) == 0)
        {
            url_decode(p + klen + 1, seglen - klen - 1, out, cap);
            return 0;
        }

        if (amp == NULL)
        {
            break;
        }
        p = amp + 1;
    }

    return -1;
}

/* ================= rute ================= */

static void route_post(int fd, const char *path, const char *body)
{
    char seqs[32];
    char act[16];
    char on[8];
    char name[128];
    char value[1100];
    unsigned long seq = 0;

    if (form_get(body, "seq", seqs, sizeof seqs) == 0)
    {
        seq = strtoul(seqs, NULL, 10);
    }

    if (strcmp(path, "/api/decision") == 0)
    {
        if (form_get(body, "action", act, sizeof act) != 0 ||
            (strcmp(act, "forward") != 0 && strcmp(act, "drop") != 0))
        {
            send_err(fd, 400, "Actiune necunoscuta");
            return;
        }
        reply_edit(fd, intercept_decide(seq, act[0] == 'f' ? CHOICE_FORWARD : CHOICE_DROP));
    }
    else if (strcmp(path, "/api/header") == 0)
    {
        if (form_get(body, "name", name, sizeof name) != 0)
        {
            send_err(fd, 400, "Lipseste numele headerului");
            return;
        }
        if (form_get(body, "value", value, sizeof value) != 0)
        {
            value[0] = '\0';
        }
        reply_edit(fd, intercept_edit_set(seq, trim(name), trim(value)));
    }
    else if (strcmp(path, "/api/header/delete") == 0)
    {
        if (form_get(body, "name", name, sizeof name) != 0)
        {
            send_err(fd, 400, "Lipseste numele headerului");
            return;
        }
        reply_edit(fd, intercept_edit_del(seq, trim(name)));
    }
    else if (strcmp(path, "/api/intercept") == 0)
    {
        if (form_get(body, "on", on, sizeof on) != 0)
        {
            send_err(fd, 400, "Lipseste parametrul on");
            return;
        }
        intercept_set_on(on[0] == '1');
        send_state(fd);
    }
    else
    {
        send_err(fd, 404, "Adresa nu exista");
    }
}

static void route(int fd, Request *r, const char *body)
{
    char *q = strchr(r->url, '?');
    int is_get = strcmp(r->method, "GET") == 0;
    int is_post = strcmp(r->method, "POST") == 0;

    if (q != NULL)
    {
        *q = '\0';
    }

    if (is_get && (strcmp(r->url, "/") == 0 || strcmp(r->url, "/index.html") == 0))
    {
        serve_ui(fd);
    }
    else if (is_get && strcmp(r->url, "/favicon.ico") == 0)
    {
        send_resp(fd, 204, "text/plain", "", 0, 0);
    }
    else if (is_get && strcmp(r->url, "/api/state") == 0)
    {
        send_state(fd);
    }
    else if (is_get && strcmp(r->url, "/api/history") == 0)
    {
        send_history(fd);
    }
    else if (is_post && strncmp(r->url, "/api/", 5) == 0)
    {
        route_post(fd, r->url, body);
    }
    else
    {
        send_err(fd, 404, "Adresa nu exista");
    }
}

/* ================= citirea cererii ================= */

/* Host / Origin trebuie sa fie adresa interfetei (apara de DNS rebinding si
   de paginile altor site-uri care ar incerca sa trimita comenzi proxy-ului) */
static int allowed(const char *v, const char *prefix)
{
    char a[64];
    char b[64];

    snprintf(a, sizeof a, "%s127.0.0.1:%d", prefix, web_port);
    snprintf(b, sizeof b, "%slocalhost:%d", prefix, web_port);
    return strcasecmp(v, a) == 0 || strcasecmp(v, b) == 0;
}

/* 0 = ok, -1 = conexiune inchisa / timeout, -2 = cerere invalida sau prea mare */
static int read_request(int fd, char *data, size_t cap, Message *m, size_t *hend_out)
{
    size_t len = 0;
    size_t hend;
    char *e;
    const char *cl;
    long long clen;

    data[0] = '\0';
    while ((e = strstr(data, "\r\n\r\n")) == NULL)
    {
        ssize_t n;

        if (len + 1 >= cap)
        {
            return -2;
        }

        n = recv(fd, data + len, cap - 1 - len, 0);
        if (n <= 0)
        {
            return -1;
        }

        len += (size_t)n;
        data[len] = '\0';
    }

    hend = (size_t)(e - data) + 4;
    if (parse_message_head(data, m) < 0)
    {
        return -2;
    }

    cl = find_header(m, "Content-Length");
    clen = cl != NULL ? strtoll(cl, NULL, 10) : 0;
    if (clen < 0 || clen > WEB_BODY_MAX || hend + (size_t)clen >= cap)
    {
        return -2;
    }

    while (len < hend + (size_t)clen)
    {
        ssize_t n = recv(fd, data + len, hend + (size_t)clen - len, 0);

        if (n <= 0)
        {
            return -1;
        }
        len += (size_t)n;
    }

    data[hend + (size_t)clen] = '\0';
    *hend_out = hend;
    return 0;
}

static void serve(int fd)
{
    struct timeval tv = {5, 0};
    char *data = malloc(WEB_REQ_MAX);
    Message *m = malloc(sizeof *m);
    Request r;
    char first[2304];
    size_t hend = 0;
    int rc;

    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);

    if (data == NULL || m == NULL)
    {
        send_text(fd, 500, "Memorie insuficienta\n");
        free(data);
        free(m);
        return;
    }

    rc = read_request(fd, data, WEB_REQ_MAX, m, &hend);

    if (rc == -2)
    {
        send_err(fd, 400, "Cerere HTTP invalida");
    }
    else if (rc == 0)
    {
        const char *host = find_header(m, "Host");
        const char *origin = find_header(m, "Origin");

        snprintf(first, sizeof first, "%s", m->first);

        if (parse_request_line(first, &r) < 0)
        {
            send_err(fd, 400, "Cerere HTTP invalida");
        }
        else if (host == NULL || !allowed(host, ""))
        {
            send_err(fd, 403, "Host nepermis");
        }
        else if (strcmp(r.method, "POST") == 0 && origin != NULL && !allowed(origin, "http://"))
        {
            send_err(fd, 403, "Origine nepermisa");
        }
        else
        {
            route(fd, &r, data + hend);
        }
    }

    free(data);
    free(m);
}

/* ================= thread-uri + pornire ================= */

static void *conn_thread(void *arg)
{
    int fd = *(int *)arg;

    free(arg);
    serve(fd);
    close(fd);
    return NULL;
}

static void *accept_thread(void *unused)
{
    (void)unused;

    for (;;)
    {
        int cli = accept(web_srv, NULL, NULL);
        int *arg;
        pthread_t t;

        if (cli < 0)
        {
            usleep(100000);
            continue;
        }

        arg = malloc(sizeof *arg);
        if (arg == NULL)
        {
            close(cli);
            continue;
        }
        *arg = cli;

        if (pthread_create(&t, NULL, conn_thread, arg) != 0)
        {
            free(arg);
            close(cli);
            continue;
        }
        pthread_detach(t);
    }

    return NULL;
}

int web_start(int port, const char *ui, const char *history)
{
    struct sockaddr_in addr;
    int on = 1;
    pthread_t t;
    int srv;

    snprintf(ui_path, sizeof ui_path, "%s", ui);
    snprintf(hist_path, sizeof hist_path, "%s", history != NULL ? history : "");
    web_port = port;

    srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0)
    {
        return -1;
    }
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);

    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((unsigned short)port);

    if (bind(srv, (struct sockaddr *)&addr, sizeof addr) < 0 || listen(srv, 16) < 0)
    {
        close(srv);
        return -1;
    }

    web_srv = srv;
    if (pthread_create(&t, NULL, accept_thread, NULL) != 0)
    {
        close(srv);
        return -1;
    }
    pthread_detach(t);
    return 0;
}
