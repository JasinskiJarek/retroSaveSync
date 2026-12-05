/* SaveSync Retro - HTTP/1.1 + TLS 1.2 (BearSSL), jedno połączenie na żądanie, wznawianie sesji TLS.
 * Na Pentium II najdroższy jest pierwszy uścisk dłoni TLS - kolejne połączenia wznawiają sesję. */
#include "http.h"
#include "bearssl.h"

#include "anchors_gen.c"            /* TAs[], TAs_NUM: GTS Root R1/R3/R4, GlobalSign R3, GlobalSign ECC R4 */

#define HDR_MAX   (32 * 1024)
#define MEM_MAX   (8u * 1024 * 1024)
#define IO_TIMEOUT 60000

/* ---- certyfikaty główne: wbudowane + certs.pem ---- */
static br_x509_trust_anchor *g_ta;
static size_t g_nta;

static void dn_append(void *ctx, const void *buf, size_t len) { sb_addn((sb_t *)ctx, (const char *)buf, len); }

static void *blobdup(const void *p, size_t n) {
    void *d = malloc(n ? n : 1);
    if (d) memcpy(d, p, n);
    return d;
}

static int add_der(const unsigned char *der, size_t len) {
    br_x509_decoder_context *dc = (br_x509_decoder_context *)malloc(sizeof *dc);
    if (!dc) return -1;
    sb_t dn;
    sb_init(&dn);
    br_x509_decoder_init(dc, dn_append, &dn);
    br_x509_decoder_push(dc, der, len);
    br_x509_pkey *pk = br_x509_decoder_get_pkey(dc);
    br_x509_trust_anchor ta;
    memset(&ta, 0, sizeof ta);
    int r = -1;
    if (pk && dn.len) {
        ta.dn.data = (unsigned char *)blobdup(dn.buf, dn.len);
        ta.dn.len = dn.len;
        ta.flags = br_x509_decoder_isCA(dc) ? BR_X509_TA_CA : 0;
        ta.pkey.key_type = pk->key_type;
        if (pk->key_type == BR_KEYTYPE_RSA) {
            ta.pkey.key.rsa.n = (unsigned char *)blobdup(pk->key.rsa.n, pk->key.rsa.nlen);
            ta.pkey.key.rsa.nlen = pk->key.rsa.nlen;
            ta.pkey.key.rsa.e = (unsigned char *)blobdup(pk->key.rsa.e, pk->key.rsa.elen);
            ta.pkey.key.rsa.elen = pk->key.rsa.elen;
            r = 0;
        } else if (pk->key_type == BR_KEYTYPE_EC) {
            ta.pkey.key.ec.curve = pk->key.ec.curve;
            ta.pkey.key.ec.q = (unsigned char *)blobdup(pk->key.ec.q, pk->key.ec.qlen);
            ta.pkey.key.ec.qlen = pk->key.ec.qlen;
            r = 0;
        }
    }
    if (!r) {
        br_x509_trust_anchor *nv = (br_x509_trust_anchor *)realloc(g_ta, sizeof *g_ta * (g_nta + 1));
        if (nv) { g_ta = nv; g_ta[g_nta++] = ta; } else r = -1;
    }
    sb_free(&dn);
    free(dc);
    return r;
}

int http_add_anchors_pem(const char *pem, size_t len) {
    br_pem_decoder_context *pc = (br_pem_decoder_context *)malloc(sizeof *pc);
    if (!pc) return 0;
    br_pem_decoder_init(pc);
    sb_t der;
    sb_init(&der);
    bool in = false;
    int added = 0;
    while (len) {
        size_t k = br_pem_decoder_push(pc, pem, len);
        pem += k;
        len -= k;
        switch (br_pem_decoder_event(pc)) {
        case BR_PEM_BEGIN_OBJ:
            in = !strcmp(br_pem_decoder_name(pc), "CERTIFICATE");
            der.len = 0;
            br_pem_decoder_setdest(pc, in ? dn_append : NULL, in ? &der : NULL);
            break;
        case BR_PEM_END_OBJ:
            if (in && der.len && !add_der((const unsigned char *)der.buf, der.len)) added++;
            in = false;
            break;
        case BR_PEM_ERROR:
            len = 0;
            break;
        }
    }
    sb_free(&der);
    free(pc);
    return added;
}

/* ---- losowość: HMAC-DRBG zasilany raz przy starcie ---- */
static br_hmac_drbg_context g_drbg;
static os_lock g_lock;

/* ---- pamięć sesji TLS (wznawianie: bez kosztownej wymiany kluczy) ---- */
typedef struct { char host[64]; br_ssl_session_parameters sp; bool ok; } sess_t;
static sess_t g_sess[4];

int http_init(void) {
    g_lock = os_lock_new();
    unsigned char seed[48];
    os_entropy(seed, sizeof seed);
    br_hmac_drbg_init(&g_drbg, &br_sha256_vtable, seed, sizeof seed);
    g_ta = (br_x509_trust_anchor *)malloc(sizeof TAs);
    if (!g_ta) return -1;
    memcpy(g_ta, TAs, sizeof TAs);
    g_nta = TAs_NUM;
    return os_net_init();
}

void http_free(http_resp_t *rs) {
    free(rs->body);
    rs->body = NULL;
    rs->body_len = 0;
}

/* ---- połączenie: zwykłe albo TLS ---- */
typedef struct {
    os_sock s;
    bool tls;
    br_ssl_client_context cc;
    br_x509_minimal_context xc;
    br_sslio_context io;
    unsigned char buf[BR_SSL_BUFSIZE_BIDI];
} conn_t;

static int sock_read(void *ctx, unsigned char *b, size_t n) {
    int r = os_recv(*(os_sock *)ctx, b, (int)n, IO_TIMEOUT);
    return r <= 0 ? -1 : r;
}

static int sock_write(void *ctx, const unsigned char *b, size_t n) {
    int w = os_send(*(os_sock *)ctx, b, (int)n, IO_TIMEOUT);
    return w <= 0 ? -1 : w;
}

/* TLS 1.2, kolejność szyfrów pod stare procesory: ChaCha20 (bez AES-NI) przed AES-GCM */
static const uint16_t SUITES[] = {
    BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256, BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
    BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256, BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
    BR_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384, BR_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384,
    BR_TLS_ECDHE_ECDSA_WITH_AES_128_CBC_SHA256, BR_TLS_ECDHE_RSA_WITH_AES_128_CBC_SHA256,
    BR_TLS_ECDHE_ECDSA_WITH_AES_128_CBC_SHA, BR_TLS_ECDHE_RSA_WITH_AES_128_CBC_SHA,
    BR_TLS_RSA_WITH_AES_128_GCM_SHA256, BR_TLS_RSA_WITH_AES_128_CBC_SHA,
};

static const char *tls_err_text(int e) {
    switch (e) {
    case BR_ERR_X509_EXPIRED: return "certificate expired or not yet valid - check the date and time";
    case BR_ERR_X509_NOT_TRUSTED: return "certificate not trusted (unknown root - add it to certs.pem)";
    case BR_ERR_X509_BAD_SERVER_NAME: return "certificate name mismatch";
    case BR_ERR_BAD_VERSION: case BR_ERR_BAD_CIPHER_SUITE: return "server refused TLS 1.2 parameters";
    case BR_ERR_NO_RANDOM: return "no random seed";
    case BR_ERR_IO: return "connection broken";
    default: return "TLS error";
    }
}

static int c_write(conn_t *c, const void *b, size_t n) {
    if (c->tls) return br_sslio_write_all(&c->io, b, n);
    const char *p = (const char *)b;
    while (n) {
        int w = os_send(c->s, p, (int)n, IO_TIMEOUT);
        if (w <= 0) return -1;
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

static int c_flush(conn_t *c) { return c->tls ? br_sslio_flush(&c->io) : 0; }

static int c_read(conn_t *c, void *b, size_t n) {
    if (c->tls) return br_sslio_read(&c->io, b, n);
    return os_recv(c->s, b, (int)n, IO_TIMEOUT);
}

static void set_err(http_resp_t *rs, conn_t *c, const char *what) {
    if (rs->err[0]) return;
    if (c && c->tls) {
        int e = br_ssl_engine_last_error(&c->cc.eng);
        if (e) { fmt(rs->err, sizeof rs->err, "%s: %s (%d)", what, tls_err_text(e), e); return; }
    }
    str_cpy(rs->err, what, sizeof rs->err);
}

static void url_split(const char *url, bool *tls, char *host, size_t hn, int *port, const char **path) {
    *tls = !str_nicmp(url, "https://", 8);
    const char *h = url + (*tls ? 8 : 7);
    const char *e = h;
    while (*e && *e != '/' && *e != ':') e++;
    size_t l = (size_t)(e - h) < hn - 1 ? (size_t)(e - h) : hn - 1;
    memcpy(host, h, l);
    host[l] = 0;
    *port = *tls ? 443 : 80;
    if (*e == ':') *port = (int)parse_u64(e + 1, &e, 10);
    *path = *e ? e : "/";
}

static void hdr_val(const char *hdrs, const char *name, char *out, size_t n) {
    out[0] = 0;
    size_t nl = strlen(name);
    for (const char *p = hdrs; p && *p; ) {
        if (!str_nicmp(p, name, nl) && p[nl] == ':') {
            const char *v = p + nl + 1;
            while (*v == ' ') v++;
            const char *e = v;
            while (*e && *e != '\r' && *e != '\n') e++;
            size_t l = (size_t)(e - v) < n - 1 ? (size_t)(e - v) : n - 1;
            memcpy(out, v, l);
            out[l] = 0;
            return;
        }
        p = strchr(p, '\n');
        if (p) p++;
    }
}

/* odbiór treści: do pliku (2xx z out_file) albo do pamięci */
typedef struct { http_resp_t *rs; os_file f; sb_t mem; bool err; uint64_t got; const http_req_t *rq; } sink_t;

static void sink_put(sink_t *k, const char *b, size_t n) {
    if (!n || k->err) return;
    k->got += n;
    if (k->f) {
        if (os_write(k->f, b, (uint32_t)n) < 0) k->err = true;
        if (k->rq->progress) k->rq->progress(k->rq->pctx, k->got, k->rq->prog_total);
    } else if (k->mem.len + n <= MEM_MAX) sb_addn(&k->mem, b, n);
}

int http_request(const http_req_t *rq, http_resp_t *rs) {
    memset(rs, 0, sizeof *rs);
    char host[128];
    int port;
    bool tls;
    const char *path;
    url_split(rq->url, &tls, host, sizeof host, &port, &path);

    conn_t *c = (conn_t *)calloc(1, sizeof *c);
    char *hbuf = (char *)malloc(HDR_MAX + 1);
    char *iob = (char *)malloc(64 * 1024);
    int ret = -1;
    sink_t k;
    memset(&k, 0, sizeof k);
    sb_init(&k.mem);
    k.rs = rs;
    k.rq = rq;
    if (!c || !hbuf || !iob) { str_cpy(rs->err, "out of memory", sizeof rs->err); goto out; }
    c->s = -1;

    c->s = os_connect(host, port, 20000);
    if (c->s == -1) { fmt(rs->err, sizeof rs->err, "cannot connect to %s", host); goto out; }
    c->tls = tls;
    if (tls) {
        br_ssl_client_init_full(&c->cc, &c->xc, g_ta, g_nta);
        br_ssl_engine_set_versions(&c->cc.eng, BR_TLS12, BR_TLS12);
        br_ssl_engine_set_suites(&c->cc.eng, SUITES, sizeof SUITES / sizeof SUITES[0]);
        br_ssl_engine_set_buffer(&c->cc.eng, c->buf, sizeof c->buf, 1);
        int64_t now = os_now();                         /* czas do sprawdzenia ważności certyfikatów */
        br_x509_minimal_set_time(&c->xc, (uint32_t)(now / 86400 + 719528), (uint32_t)(now % 86400));
        unsigned char seed[32];
        os_lock_on(g_lock);
        br_hmac_drbg_generate(&g_drbg, seed, sizeof seed);
        int slot = -1;
        for (int i = 0; i < 4; i++) if (g_sess[i].ok && !strcmp(g_sess[i].host, host)) slot = i;
        if (slot >= 0) br_ssl_engine_set_session_parameters(&c->cc.eng, &g_sess[slot].sp);
        os_lock_off(g_lock);
        br_ssl_engine_inject_entropy(&c->cc.eng, seed, sizeof seed);
        br_ssl_client_reset(&c->cc, host, slot >= 0);
        br_sslio_init(&c->io, &c->cc.eng, sock_read, &c->s, sock_write, &c->s);
    }

    /* żądanie */
    {
        sb_t h;
        sb_init(&h);
        uint64_t blen = rq->body_file ? rq->body_n : rq->body_len;
        bool has_body = rq->body_file || rq->body || !strcmp(rq->method, "POST") || !strcmp(rq->method, "PUT");
        sb_printf(&h, "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: SaveSyncRetro\r\nConnection: close\r\n", rq->method, path, host);
        if (has_body) sb_printf(&h, "Content-Length: %llu\r\n", (unsigned long long)blen);
        if (rq->headers) sb_add(&h, rq->headers);
        sb_add(&h, "\r\n");
        int w = c_write(c, h.buf, h.len);
        sb_free(&h);
        if (w < 0) { set_err(rs, c, "send failed"); goto out; }
        if (rq->body && rq->body_len && c_write(c, rq->body, rq->body_len) < 0) { set_err(rs, c, "send failed"); goto out; }
        if (rq->body_file) {
            if (os_seek(rq->body_file, rq->body_off)) { str_cpy(rs->err, "file seek failed", sizeof rs->err); goto out; }
            uint64_t left = rq->body_n, sent = 0;
            while (left) {
                uint32_t want = left < 64 * 1024 ? (uint32_t)left : 64 * 1024;
                int r = os_read(rq->body_file, iob, want);
                if (r <= 0) { str_cpy(rs->err, "file read failed", sizeof rs->err); goto out; }
                if (c_write(c, iob, (size_t)r) < 0) { set_err(rs, c, "upload interrupted"); goto out; }
                left -= (uint64_t)r;
                sent += (uint64_t)r;
                if (rq->progress) rq->progress(rq->pctx, rq->prog_base + sent, rq->prog_total);
            }
        }
        if (c_flush(c) < 0) { set_err(rs, c, "send failed"); goto out; }
    }

    /* nagłówki odpowiedzi */
    size_t hl = 0;
    char *body0 = NULL;
    while (hl < HDR_MAX) {
        int r = c_read(c, hbuf + hl, HDR_MAX - hl);
        if (r <= 0) { set_err(rs, c, "no response"); goto out; }
        hl += (size_t)r;
        hbuf[hl] = 0;
        body0 = strstr(hbuf, "\r\n\r\n");
        if (body0) break;
    }
    if (!body0) { str_cpy(rs->err, "bad response", sizeof rs->err); goto out; }
    *body0 = 0;
    body0 += 4;
    {
        const char *sp = strchr(hbuf, ' ');
        rs->status = sp ? (int)parse_u64(sp + 1, NULL, 10) : 0;
    }
    char cl[32], te[32];
    hdr_val(hbuf, "Content-Length", cl, sizeof cl);
    hdr_val(hbuf, "Transfer-Encoding", te, sizeof te);
    hdr_val(hbuf, "Location", rs->location, sizeof rs->location);
    hdr_val(hbuf, "Range", rs->range, sizeof rs->range);
    bool chunked = str_istr(te, "chunked") != NULL;
    bool known = cl[0] != 0;
    uint64_t want = known ? parse_u64(cl, NULL, 10) : 0;
    if (rq->out_file && rs->status >= 200 && rs->status < 300) k.f = rq->out_file;
    if (!strcmp(rq->method, "HEAD") || rs->status == 204 || rs->status == 304) { known = true; want = 0; chunked = false; }

    size_t pre = hl - (size_t)(body0 - hbuf);           /* bajty treści przeczytane razem z nagłówkami */
    if (!chunked) {
        sink_put(&k, body0, known && pre > want ? (size_t)want : pre);
        while (!k.err && (!known || k.got < want)) {
            int r = c_read(c, iob, 64 * 1024);
            if (r <= 0) { if (known) { set_err(rs, c, "response cut off"); k.err = true; } break; }
            uint64_t take = known && k.got + (uint64_t)r > want ? want - k.got : (uint64_t)r;
            sink_put(&k, iob, (size_t)take);
        }
    } else {
        /* chunked: przetwarzanie strumieniowe z małego bufora */
        sb_t raw;
        sb_init(&raw);
        sb_addn(&raw, body0, pre);
        size_t pos = 0;
        for (;;) {
            char *crlf = raw.buf ? strstr(raw.buf + pos, "\r\n") : NULL;
            while (!crlf) {
                int r = c_read(c, iob, 64 * 1024);
                if (r <= 0) { set_err(rs, c, "response cut off"); k.err = true; break; }
                sb_addn(&raw, iob, (size_t)r);
                crlf = strstr(raw.buf + pos, "\r\n");
            }
            if (k.err) break;
            uint64_t n = parse_u64(raw.buf + pos, NULL, 16);
            pos = (size_t)(crlf - raw.buf) + 2;
            if (!n) break;
            while (raw.len - pos < n + 2) {
                int r = c_read(c, iob, 64 * 1024);
                if (r <= 0) { set_err(rs, c, "response cut off"); k.err = true; break; }
                sb_addn(&raw, iob, (size_t)r);
            }
            if (k.err) break;
            sink_put(&k, raw.buf + pos, (size_t)n);
            pos += (size_t)n + 2;
            if (pos > 1024 * 1024) {                     /* nie trzymaj całości w pamięci */
                memmove(raw.buf, raw.buf + pos, raw.len - pos);
                raw.len -= pos;
                raw.buf[raw.len] = 0;
                pos = 0;
            }
        }
        sb_free(&raw);
    }
    if (k.err && k.f) { if (!rs->err[0]) str_cpy(rs->err, "write failed", sizeof rs->err); goto out; }
    if (k.err) goto out;
    ret = 0;

    /* zapamiętaj sesję TLS na kolejne połączenia */
    if (tls) {
        os_lock_on(g_lock);
        int slot = -1;
        for (int i = 0; i < 4 && slot < 0; i++) if (!strcmp(g_sess[i].host, host) || !g_sess[i].host[0]) slot = i;
        if (slot < 0) slot = 0;
        str_cpy(g_sess[slot].host, host, sizeof g_sess[slot].host);
        br_ssl_engine_get_session_parameters(&c->cc.eng, &g_sess[slot].sp);
        g_sess[slot].ok = true;
        os_lock_off(g_lock);
    }

out:
    if (ret && !rs->status && !rs->err[0]) str_cpy(rs->err, "network error", sizeof rs->err);
    if (!k.mem.buf) sb_add(&k.mem, "");
    rs->body = k.mem.buf;
    rs->body_len = k.mem.len;
    if (c) {
        if (c->s != -1) os_closesock(c->s);
        memset(c, 0, sizeof *c);
    }
    free(c);
    free(hbuf);
    free(iob);
    return ret;
}
