#ifndef CHRONOVA_HTTP_SERVER_H
#define CHRONOVA_HTTP_SERVER_H

#include "common.h"
#include "workspace.h"
#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char root_dir[1024];
    char db_path[1024];
    char static_dir[1024];
    char template_path[1024];
    char demo_dir[1024];
    char web_dir[1024];
    int port;
    bool bind_any;
} ServerConfig;

typedef struct {
    int status;
    char content_type[128];
    char extra_headers[512];
    uint8_t *body;
    size_t body_len;
} HttpResponse;

void http_response_free(HttpResponse *resp);

/* Dispatch a single HTTP request using an open Store/Workspace (used by both WinSock server and tests). */
void http_dispatch(const ServerConfig *cfg, Store *store,
                   const char *method, const char *raw_target,
                   const char *content_type, const char *origin, const char *host,
                   const uint8_t *body, size_t body_len,
                   HttpResponse *resp);

/* Run blocking WinSock2 HTTP server on 127.0.0.1:cfg->port until Ctrl+C. */
int http_serve(const ServerConfig *cfg);

#endif
