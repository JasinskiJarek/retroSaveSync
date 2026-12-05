/* SaveSync Retro - klient HTTP/1.1 z własnym TLS 1.2 (BearSSL) - Windows 95 nie zna TLS 1.2 */
#ifndef HTTP_H
#define HTTP_H
#include "os.h"

typedef void (*http_prog_fn)(void *ctx, uint64_t done, uint64_t total);

typedef struct {
    const char *method;          /* GET, POST, PUT, DELETE */
    const char *url;             /* https://... (http://... tylko do testów) */
    const char *headers;         /* dodatkowe linie "Nazwa: wartość\r\n" */
    const void *body;            /* treść z pamięci */
    uint32_t    body_len;
    os_file     body_file;       /* albo fragment pliku */
    uint64_t    body_off, body_n;
    os_file     out_file;        /* treść odpowiedzi 2xx do pliku (pobieranie) */
    http_prog_fn progress;
    void       *pctx;
    uint64_t    prog_base, prog_total;
} http_req_t;

typedef struct {
    int    status;               /* 0 = brak odpowiedzi (sieć/TLS) */
    char  *body;                 /* zawsze zakończone \0 (może być puste) */
    size_t body_len;
    char   location[512];
    char   range[64];
    char   err[160];             /* opis błędu sieci/TLS */
} http_resp_t;

int  http_init(void);            /* 0 = ok */
int  http_request(const http_req_t *rq, http_resp_t *rs);   /* 0 = jest odpowiedź HTTP */
void http_free(http_resp_t *rs);
int  http_add_anchors_pem(const char *pem, size_t len);      /* dodatkowe certyfikaty główne (certs.pem) */
#endif
