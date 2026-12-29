#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET SockFd;
#define INVALID_SOCK INVALID_SOCKET
#define SOCK_ERR SOCKET_ERROR
#define sock_close(s) closesocket(s)
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
typedef int SockFd;
#define INVALID_SOCK (-1)
#define SOCK_ERR (-1)
#define sock_close(s) close(s)
#endif

#include "http_server.h"
#include "base64.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_REQUEST_BODY (24u * 1024u * 1024u)
#define MAX_TEXT_BYTES   (512u * 1024u)

void http_response_free(HttpResponse *resp) {
    if (!resp) return;
    free(resp->body);
    resp->body = NULL;
    resp->body_len = 0;
}

static const char *status_text(int status) {
    switch (status) {
        case 200: return "OK";
        case 201: return "Created";
        case 400: return "Bad Request";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 409: return "Conflict";
        case 413: return "Payload Too Large";
        case 500: return "Internal Server Error";
        default: return "OK";
    }
}

static void set_response(HttpResponse *resp, int status, const char *ctype,
                         const char *extra_hdrs, const void *data, size_t len) {
    memset(resp, 0, sizeof(*resp));
    resp->status = status;
    snprintf(resp->content_type, sizeof(resp->content_type), "%s", ctype);
    if (extra_hdrs) snprintf(resp->extra_headers, sizeof(resp->extra_headers), "%s", extra_hdrs);
    resp->body = (uint8_t *)malloc(len ? len : 1);
    if (resp->body) {
        if (len > 0 && data) memcpy(resp->body, data, len);
        resp->body_len = len;
    }
}

static void set_json_response(HttpResponse *resp, int status, const JsonVal *v) {
    size_t len = 0;
    char *s = json_stringify(v, false, &len);
    if (!s) {
        const char *fallback = "{\"error\":\"Out of memory\"}";
        set_response(resp, 500, "application/json", NULL, fallback, strlen(fallback));
        return;
    }
    set_response(resp, status, "application/json", NULL, s, len);
    free(s);
}

static void set_error_response(HttpResponse *resp, int status, const char *msg) {
    JsonVal *obj = json_obj();
    json_obj_set(obj, "error", json_str(msg ? msg : "Request failed."));
    set_json_response(resp, status ? status : 400, obj);
    json_free(obj);
}

static int ci_strncmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned char ca = (unsigned char)tolower((unsigned char)a[i]);
        unsigned char cb = (unsigned char)tolower((unsigned char)b[i]);
        if (ca != cb) return (int)ca - (int)cb;
        if (ca == 0) return 0;
    }
    return 0;
}

static const char *ci_strstr(const char *hay, const char *needle) {
    size_t nlen = strlen(needle);
    if (nlen == 0) return hay;
    for (const char *p = hay; *p; p++) {
        if (ci_strncmp(p, needle, nlen) == 0) return p;
    }
    return NULL;
}

static bool parse_int64_str(const char *s, int64_t *out) {
    if (!s || !*s) return false;
    char *ep = NULL;
    long long v = strtoll(s, &ep, 10);
    if (*ep != '\0') return false;
    *out = (int64_t)v;
    return true;
}

static bool get_query_param(const char *query, const char *key, char *out, size_t out_sz) {
    if (!query || !*query) return false;
    size_t klen = strlen(key);
    const char *p = query;
    while (*p) {
        const char *amp = strchr(p, '&');
        size_t part_len = amp ? (size_t)(amp - p) : strlen(p);
        const char *eq = (const char *)memchr(p, '=', part_len);
        size_t nlen = eq ? (size_t)(eq - p) : part_len;
        if (nlen == klen && memcmp(p, key, klen) == 0) {
            size_t vlen = eq ? (part_len - nlen - 1) : 0;
            if (vlen >= out_sz) vlen = out_sz - 1;
            if (vlen > 0) memcpy(out, eq + 1, vlen);
            out[vlen] = '\0';
            return true;
        }
        if (!amp) break;
        p = amp + 1;
    }
    return false;
}

static void secure_filename(const char *raw, char *out, size_t out_sz) {
    if (!raw) { out[0] = '\0'; return; }
    /* Strip directory prefixes */
    const char *base = raw;
    for (const char *p = raw; *p; p++) {
        if (*p == '/' || *p == '\\') base = p + 1;
    }
    size_t j = 0;
    for (const char *p = base; *p && j + 1 < out_sz; p++) {
        unsigned char c = (unsigned char)*p;
        if (isalnum(c) || c == '.' || c == '_' || c == '-') {
            out[j++] = (char)c;
        } else if (c == ' ') {
            out[j++] = '_';
        }
    }
    out[j] = '\0';
    while (j > 0 && (out[j - 1] == '.' || out[j - 1] == '_')) {
        out[--j] = '\0';
    }
    size_t lead = 0;
    while (out[lead] == '.' || out[lead] == '_') lead++;
    if (lead > 0) memmove(out, out + lead, strlen(out + lead) + 1);
}

static const char *file_ext_lower(const char *name, char buf[16]) {
    const char *dot = strrchr(name, '.');
    if (!dot) { buf[0] = '\0'; return buf; }
    size_t i = 0;
    for (; dot[i] && i < 15; i++) buf[i] = (char)tolower((unsigned char)dot[i]);
    buf[i] = '\0';
    return buf;
}

static bool is_text_ext(const char *ext) {
    static const char *EXTS[] = { ".txt", ".py", ".c", ".h", ".html", ".css", ".js", ".json", ".md" };
    for (size_t i = 0; i < sizeof(EXTS) / sizeof(EXTS[0]); i++) {
        if (strcmp(ext, EXTS[i]) == 0) return true;
    }
    return false;
}

static bool is_image_ext(const char *ext) {
    static const char *EXTS[] = { ".png", ".jpg", ".jpeg", ".webp" };
    for (size_t i = 0; i < sizeof(EXTS) / sizeof(EXTS[0]); i++) {
        if (strcmp(ext, EXTS[i]) == 0) return true;
    }
    return false;
}

static const char *mime_for_path(const char *path) {
    char ext[16];
    file_ext_lower(path, ext);
    if (strcmp(ext, ".html") == 0) return "text/html; charset=utf-8";
    if (strcmp(ext, ".css") == 0)  return "text/css; charset=utf-8";
    if (strcmp(ext, ".js") == 0)   return "application/javascript; charset=utf-8";
    if (strcmp(ext, ".json") == 0) return "application/json; charset=utf-8";
    if (strcmp(ext, ".svg") == 0)  return "image/svg+xml";
    if (strcmp(ext, ".png") == 0)  return "image/png";
    if (strcmp(ext, ".jpg") == 0 || strcmp(ext, ".jpeg") == 0) return "image/jpeg";
    if (strcmp(ext, ".webp") == 0) return "image/webp";
    if (strcmp(ext, ".md") == 0 || strcmp(ext, ".txt") == 0) return "text/plain; charset=utf-8";
    return "application/octet-stream";
}

static bool read_disk_file(const char *path, uint8_t **out_data, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return false; }
    long sz = ftell(f);
    if (sz < 0) { fclose(f); return false; }
    rewind(f);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return false; }
    size_t n = sz > 0 ? fread(buf, 1, (size_t)sz, f) : 0;
    fclose(f);
    buf[n] = 0;
    *out_data = buf;
    *out_len = n;
    return true;
}

static const void *mem_find(const void *hay, size_t hay_len, const void *needle, size_t needle_len) {
    if (needle_len == 0) return hay;
    if (hay_len < needle_len) return NULL;
    const uint8_t *h = (const uint8_t *)hay;
    const uint8_t *n = (const uint8_t *)needle;
    for (size_t i = 0; i <= hay_len - needle_len; i++) {
        if (h[i] == n[0] && memcmp(h + i, n, needle_len) == 0) {
            return h + i;
        }
    }
    return NULL;
}

static bool parse_multipart_file(const char *content_type, const uint8_t *body, size_t body_len,
                                 char *out_filename, size_t fname_sz,
                                 const uint8_t **out_payload, size_t *out_plen) {
    if (!content_type) return false;
    const char *bpos = ci_strstr(content_type, "boundary=");
    if (!bpos) return false;
    bpos += 9;
    char boundary[256];
    size_t bi = 0;
    if (*bpos == '"') {
        bpos++;
        while (*bpos && *bpos != '"' && bi + 1 < sizeof(boundary)) boundary[bi++] = *bpos++;
    } else {
        while (*bpos && *bpos != ';' && !isspace((unsigned char)*bpos) && bi + 1 < sizeof(boundary)) {
            boundary[bi++] = *bpos++;
        }
    }
    boundary[bi] = '\0';
    if (bi == 0) return false;

    char delim[270];
    int dlen = snprintf(delim, sizeof(delim), "--%s", boundary);
    const uint8_t *cur = (const uint8_t *)mem_find(body, body_len, delim, (size_t)dlen);
    while (cur) {
        cur += dlen;
        size_t rem = body_len - (size_t)(cur - body);
        if (rem >= 2 && cur[0] == '-' && cur[1] == '-') break;
        if (rem >= 2 && cur[0] == '\r' && cur[1] == '\n') { cur += 2; rem -= 2; }

        const uint8_t *hdr_end = (const uint8_t *)mem_find(cur, rem, "\r\n\r\n", 4);
        if (!hdr_end) break;

        size_t hlen = (size_t)(hdr_end - cur);
        char *hdrs = xstrndup((const char *)cur, hlen);
        const uint8_t *part_start = hdr_end + 4;
        size_t after_hdr = body_len - (size_t)(part_start - body);

        char next_delim[274];
        int ndlen = snprintf(next_delim, sizeof(next_delim), "\r\n--%s", boundary);
        const uint8_t *part_end = (const uint8_t *)mem_find(part_start, after_hdr, next_delim, (size_t)ndlen);
        if (!part_end) { free(hdrs); break; }

        if (hdrs && ci_strstr(hdrs, "name=\"file\"")) {
            const char *fn = ci_strstr(hdrs, "filename=\"");
            out_filename[0] = '\0';
            if (fn) {
                fn += 10;
                const char *fn_end = strchr(fn, '"');
                if (fn_end) {
                    size_t flen = (size_t)(fn_end - fn);
                    if (flen >= fname_sz) flen = fname_sz - 1;
                    memcpy(out_filename, fn, flen);
                    out_filename[flen] = '\0';
                }
            }
            *out_payload = part_start;
            *out_plen = (size_t)(part_end - part_start);
            free(hdrs);
            return true;
        }
        free(hdrs);
        cur = part_end + 2;
    }
    return false;
}

static JsonVal *parse_json_body(const uint8_t *body, size_t body_len, Problem *prob) {
    JsonVal *v = json_parse((const char *)body, body_len);
    if (!v || v->type != JSON_OBJECT) {
        json_free(v);
        problem_set(prob, 400, "Expected a JSON object.");
        return NULL;
    }
    return v;
}

static bool req_int(const JsonVal *obj, const char *key, const char *label, int64_t *out, Problem *prob) {
    JsonVal *v = json_obj_get(obj, key);
    if (!v || v->type != JSON_INT) {
        char msg[128];
        snprintf(msg, sizeof(msg), "%s must be an integer.", label);
        problem_set(prob, 400, msg);
        return false;
    }
    *out = v->u.integer;
    return true;
}

static char *extract_message(const JsonVal *obj, bool *has_key, Problem *prob) {
    JsonVal *v = json_obj_get(obj, "message");
    if (has_key) *has_key = (v != NULL);
    if (!v) return xstrdup("Saved changes");
    if (v->type != JSON_STRING || utf8_strlen(v->u.str.ptr, v->u.str.len) > 200) {
        problem_set(prob, 400, "Version descriptions must contain at most 200 characters.");
        return NULL;
    }
    const char *s = v->u.str.ptr;
    size_t len = v->u.str.len;
    while (len > 0 && (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')) { s++; len--; }
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n')) len--;
    if (len == 0) return xstrdup("Saved changes");
    return xstrndup(s, len);
}

static bool extract_draft_pixels(const JsonVal *obj, ImageRGBA *out, Problem *prob) {
    size_t slen = 0;
    const char *val = json_obj_get_str(obj, "image", &slen);
    const char *prefix = "data:image/png;base64,";
    size_t plen = strlen(prefix);
    if (!val || slen < plen || memcmp(val, prefix, plen) != 0) {
        problem_set(prob, 400, "Provide a lossless PNG image.");
        return false;
    }
    size_t raw_len = 0;
    uint8_t *raw = base64_decode(val + plen, slen - plen, &raw_len);
    if (!raw) {
        problem_set(prob, 400, "Invalid PNG image data.");
        return false;
    }
    bool ok = img_decode(raw, raw_len, false, out, prob);
    free(raw);
    return ok;
}

static bool match_single_id_route(const char *path, const char *prefix, const char *suffix, int64_t *out_id) {
    size_t plen = strlen(prefix);
    size_t slen = strlen(suffix);
    size_t total = strlen(path);
    if (total <= plen + slen) return false;
    if (strncmp(path, prefix, plen) != 0) return false;
    if (strcmp(path + total - slen, suffix) != 0) return false;
    char num[32];
    size_t nlen = total - plen - slen;
    if (nlen == 0 || nlen >= sizeof(num)) return false;
    memcpy(num, path + plen, nlen);
    num[nlen] = '\0';
    for (size_t i = 0; i < nlen; i++) {
        if (!isdigit((unsigned char)num[i])) return false;
    }
    return parse_int64_str(num, out_id);
}

void http_dispatch(const ServerConfig *cfg, Store *store,
                   const char *method, const char *raw_target,
                   const char *content_type, const char *origin, const char *host,
                   const uint8_t *body, size_t body_len,
                   HttpResponse *resp) {
    char path[1024] = {0};
    char query[1024] = {0};
    const char *qmark = strchr(raw_target, '?');
    if (qmark) {
        size_t plen = (size_t)(qmark - raw_target);
        if (plen >= sizeof(path)) plen = sizeof(path) - 1;
        memcpy(path, raw_target, plen);
        path[plen] = '\0';
        snprintf(query, sizeof(query), "%s", qmark + 1);
    } else {
        snprintf(path, sizeof(path), "%s", raw_target);
    }

    /* Same-origin guard on mutating requests (supports HTTP & HTTPS reverse proxies like Render) */
    if ((strcmp(method, "POST") == 0 || strcmp(method, "PUT") == 0 || strcmp(method, "DELETE") == 0) &&
        origin && origin[0]) {
        char expected_http[300];
        char expected_https[300];
        snprintf(expected_http, sizeof(expected_http), "http://%s", host ? host : "");
        snprintf(expected_https, sizeof(expected_https), "https://%s", host ? host : "");
        if (ci_strncmp(origin, expected_http, strlen(expected_http) + 1) != 0 &&
            ci_strncmp(origin, expected_https, strlen(expected_https) + 1) != 0) {
            set_error_response(resp, 403, "Cross-origin writes are not supported.");
            return;
        }
    }

    /* GET / */
    if (strcmp(method, "GET") == 0 && strcmp(path, "/") == 0) {
        uint8_t *html = NULL;
        size_t hlen = 0;
        bool loaded = false;
        if (cfg->web_dir[0]) {
            char override_tpl[2048];
            snprintf(override_tpl, sizeof(override_tpl), "%s/workspace.html", cfg->web_dir);
            loaded = read_disk_file(override_tpl, &html, &hlen);
        }
        if (!loaded) {
            loaded = read_disk_file(cfg->template_path, &html, &hlen);
        }
        if (!loaded) {
            set_error_response(resp, 500, "Could not load workspace.html.");
            return;
        }
        set_response(resp, 200, "text/html; charset=utf-8", "Cache-Control: no-store\r\n", html, hlen);
        free(html);
        return;
    }

    /* GET /static/... */
    if (strcmp(method, "GET") == 0 && strncmp(path, "/static/", 8) == 0) {
        const char *rel = path + 8;
        if (strstr(rel, "..") || strchr(rel, '\\')) {
            set_error_response(resp, 404, "Not found.");
            return;
        }
        char full[2048] = {0};
        uint8_t *data = NULL;
        size_t dlen = 0;
        bool loaded = false;
        if (cfg->web_dir[0]) {
            snprintf(full, sizeof(full), "%s/static/%s", cfg->web_dir, rel);
            loaded = read_disk_file(full, &data, &dlen);
        }
        if (!loaded) {
            snprintf(full, sizeof(full), "%s/%s", cfg->static_dir, rel);
            loaded = read_disk_file(full, &data, &dlen);
        }
        if (!loaded) {
            set_error_response(resp, 404, "Static asset not found.");
            return;
        }
        set_response(resp, 200, mime_for_path(full), "Cache-Control: no-store\r\n", data, dlen);
        free(data);
        return;
    }

    Workspace ws;
    ws_init(&ws, store);
    Problem prob;
    problem_clear(&prob);

    /* GET /api/files */
    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/files") == 0) {
        JsonVal *files = ws_files(&ws, &prob);
        if (!files) { set_error_response(resp, prob.status, prob.message); return; }
        JsonVal *res = json_obj();
        json_obj_set(res, "files", files);
        set_json_response(resp, 200, res);
        json_free(res);
        return;
    }

    /* POST /api/files */
    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/files") == 0) {
        char raw_fname[256] = {0};
        const uint8_t *payload = NULL;
        size_t plen = 0;
        if (!parse_multipart_file(content_type, body, body_len, raw_fname, sizeof(raw_fname), &payload, &plen)) {
            set_error_response(resp, 400, "Choose a file to upload.");
            return;
        }
        char name[256];
        secure_filename(raw_fname, name, sizeof(name));
        char ext[16];
        file_ext_lower(name, ext);

        if (is_text_ext(ext)) {
            if (plen > MAX_TEXT_BYTES) {
                set_error_response(resp, 400, "Prototype text limit: 512 KiB.");
                return;
            }
            if (!utf8_validate((const char *)payload, plen)) {
                set_error_response(resp, 400, "Text files must use UTF-8 encoding.");
                return;
            }
            if (memchr(payload, '\0', plen) != NULL) {
                set_error_response(resp, 400, "Binary data is not supported in text files.");
                return;
            }
            JsonVal *res = ws_create_text(&ws, name, (const char *)payload, plen, (int64_t)plen, &prob);
            if (!res) { set_error_response(resp, prob.status, prob.message); return; }
            set_json_response(resp, 201, res);
            json_free(res);
            return;
        }
        if (is_image_ext(ext)) {
            ImageRGBA img = {0};
            if (!img_decode(payload, plen, true, &img, &prob)) {
                set_error_response(resp, prob.status, prob.message);
                return;
            }
            JsonVal *res = ws_create_image(&ws, name, &img, (int64_t)plen, &prob);
            if (!res) {
                img_free(&img);
                set_error_response(resp, prob.status, prob.message);
                return;
            }
            json_obj_set(res, "width", json_int(img.width));
            json_obj_set(res, "height", json_int(img.height));
            img_free(&img);
            set_json_response(resp, 201, res);
            json_free(res);
            return;
        }
        set_error_response(resp, 400, "Upload JPG, PNG, WebP, or a supported text file.");
        return;
    }

    /* POST /api/cities */
    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/cities") == 0) {
        JsonVal *data = parse_json_body(body, body_len, &prob);
        if (!data) { set_error_response(resp, prob.status, prob.message); return; }
        const char *raw_name = json_obj_get_str(data, "name", NULL);
        const char *city_name = (raw_name && raw_name[0]) ? raw_name : "New City";
        char clean_name[128];
        snprintf(clean_name, sizeof(clean_name), "%s", city_name);

        ImageRGBA img = {0};
        if (json_obj_get(data, "image") != NULL) {
            if (!extract_draft_pixels(data, &img, &prob)) {
                json_free(data);
                set_error_response(resp, prob.status, prob.message);
                return;
            }
        } else {
            if (!img_alloc(&img, 512, 512)) {
                json_free(data);
                set_error_response(resp, 500, "Out of memory.");
                return;
            }
            for (size_t i = 0; i < 512u * 512u; i++) {
                img.pixels[i * 4 + 0] = 0x78;
                img.pixels[i * 4 + 1] = 0xa8;
                img.pixels[i * 4 + 2] = 0x5a;
                img.pixels[i * 4 + 3] = 0xff;
            }
        }
        json_free(data);
        int64_t orig_sz = (int64_t)img.width * (int64_t)img.height * 4LL;
        JsonVal *res = ws_create_city(&ws, clean_name, &img, orig_sz, &prob);
        if (!res) {
            img_free(&img);
            set_error_response(resp, prob.status, prob.message);
            return;
        }
        json_obj_set(res, "width", json_int(img.width));
        json_obj_set(res, "height", json_int(img.height));
        img_free(&img);
        set_json_response(resp, 201, res);
        json_free(res);
        return;
    }

    int64_t id = 0;

    /* GET /api/files/<id> */
    if (strcmp(method, "GET") == 0 && match_single_id_route(path, "/api/files/", "", &id)) {
        JsonVal *res = ws_details(&ws, id, &prob);
        if (!res) set_error_response(resp, prob.status, prob.message);
        else { set_json_response(resp, 200, res); json_free(res); }
        return;
    }

    /* DELETE /api/files/<id> */
    if (strcmp(method, "DELETE") == 0 && match_single_id_route(path, "/api/files/", "", &id)) {
        if (!ws_delete_file(&ws, id, &prob)) {
            set_error_response(resp, prob.status, prob.message);
        } else {
            JsonVal *res = json_obj();
            json_obj_set(res, "deleted", json_int(id));
            set_json_response(resp, 200, res);
            json_free(res);
        }
        return;
    }

    /* GET /api/versions/<id> */
    if (strcmp(method, "GET") == 0 && match_single_id_route(path, "/api/versions/", "", &id)) {
        JsonVal *res = ws_version_details(&ws, id, &prob);
        if (!res) set_error_response(resp, prob.status, prob.message);
        else { set_json_response(resp, 200, res); json_free(res); }
        return;
    }

    /* GET /api/versions/<id>/content */
    if (strcmp(method, "GET") == 0 && match_single_id_route(path, "/api/versions/", "/content", &id)) {
        char *kind = NULL, *name = NULL, *text = NULL;
        size_t text_len = 0;
        ImageRGBA img = {0};
        if (!ws_content(&ws, id, &kind, &name, &text, &text_len, &img, &prob)) {
            set_error_response(resp, prob.status, prob.message);
            return;
        }
        char dl_val[8] = {0};
        bool is_dl = get_query_param(query, "download", dl_val, sizeof(dl_val)) && strcmp(dl_val, "1") == 0;
        bool is_img = (kind && (strcmp(kind, "image") == 0 || strcmp(kind, "city") == 0));

        char dl_name[300];
        if (is_img) {
            const char *dot = name ? strrchr(name, '.') : NULL;
            size_t stem_len = dot ? (size_t)(dot - name) : (name ? strlen(name) : 0);
            if (stem_len > 240) stem_len = 240;
            snprintf(dl_name, sizeof(dl_name), "%.*s.png", (int)stem_len, name ? name : "image");
        } else {
            snprintf(dl_name, sizeof(dl_name), "%s", name ? name : "file.txt");
        }

        char hdrs[512];
        if (is_dl) {
            snprintf(hdrs, sizeof(hdrs),
                     "Cache-Control: no-store\r\nContent-Disposition: attachment; filename=\"%s\"\r\n",
                     dl_name);
        } else {
            snprintf(hdrs, sizeof(hdrs), "Cache-Control: no-store\r\n");
        }

        if (is_img) {
            uint8_t *png = NULL;
            size_t plen = 0;
            if (!img_encode_png(&img, &png, &plen, &prob)) {
                set_error_response(resp, prob.status, prob.message);
            } else {
                set_response(resp, 200, "image/png", hdrs, png, plen);
                free(png);
            }
            img_free(&img);
        } else {
            set_response(resp, 200, "text/plain; charset=utf-8", hdrs, text ? text : "", text_len);
            free(text);
        }
        free(kind);
        free(name);
        return;
    }

    /* POST /api/files/<id>/versions */
    if (strcmp(method, "POST") == 0 && match_single_id_route(path, "/api/files/", "/versions", &id)) {
        JsonVal *data = parse_json_body(body, body_len, &prob);
        if (!data) { set_error_response(resp, prob.status, prob.message); return; }

        int64_t branch_id = 0, base_version = 0;
        if (!req_int(data, "branch_id", "Branch ID", &branch_id, &prob) ||
            !req_int(data, "base_version", "Base version", &base_version, &prob)) {
            json_free(data);
            set_error_response(resp, prob.status, prob.message);
            return;
        }
        char *msg = extract_message(data, NULL, &prob);
        if (!msg) {
            json_free(data);
            set_error_response(resp, prob.status, prob.message);
            return;
        }

        JsonVal *file = ws_file(&ws, id, &prob);
        if (!file) {
            free(msg); json_free(data);
            set_error_response(resp, prob.status, prob.message);
            return;
        }
        const char *kind = json_obj_get_str(file, "kind", NULL);
        JsonVal *res = NULL;
        if (kind && strcmp(kind, "text") == 0) {
            size_t tlen = 0;
            const char *txt = json_obj_get_str(data, "text", &tlen);
            if (!txt || tlen > MAX_TEXT_BYTES || memchr(txt, '\0', tlen) != NULL) {
                problem_set(&prob, 400, "Provide UTF-8 text up to 512 KiB, without NUL characters.");
            } else {
                res = ws_save_text(&ws, id, branch_id, base_version, txt, tlen, msg, &prob);
            }
        } else {
            ImageRGBA img = {0};
            if (extract_draft_pixels(data, &img, &prob)) {
                res = ws_save_image(&ws, id, branch_id, base_version, &img, msg, &prob);
                img_free(&img);
            }
        }

        json_free(file);
        free(msg);
        json_free(data);
        if (!res) set_error_response(resp, prob.status, prob.message);
        else { set_json_response(resp, 201, res); json_free(res); }
        return;
    }

    /* POST /api/files/<id>/branches */
    if (strcmp(method, "POST") == 0 && match_single_id_route(path, "/api/files/", "/branches", &id)) {
        JsonVal *data = parse_json_body(body, body_len, &prob);
        if (!data) { set_error_response(resp, prob.status, prob.message); return; }
        const char *bname = json_obj_get_str(data, "name", NULL);
        if (!bname) {
            json_free(data);
            set_error_response(resp, 400, "Provide a branch name.");
            return;
        }
        int64_t vid = 0;
        if (!req_int(data, "version_id", "Version ID", &vid, &prob)) {
            json_free(data);
            set_error_response(resp, prob.status, prob.message);
            return;
        }
        JsonVal *res = ws_create_branch(&ws, id, vid, bname, &prob);
        json_free(data);
        if (!res) set_error_response(resp, prob.status, prob.message);
        else { set_json_response(resp, 201, res); json_free(res); }
        return;
    }

    /* POST /api/files/<id>/restore */
    if (strcmp(method, "POST") == 0 && match_single_id_route(path, "/api/files/", "/restore", &id)) {
        JsonVal *data = parse_json_body(body, body_len, &prob);
        if (!data) { set_error_response(resp, prob.status, prob.message); return; }
        int64_t bid = 0, vid = 0, exp_head = 0;
        if (!req_int(data, "branch_id", "Branch ID", &bid, &prob) ||
            !req_int(data, "version_id", "Version ID", &vid, &prob) ||
            !req_int(data, "expected_head", "Expected head", &exp_head, &prob)) {
            json_free(data);
            set_error_response(resp, prob.status, prob.message);
            return;
        }
        bool has_msg = false;
        char *msg = extract_message(data, &has_msg, &prob);
        if (!msg) {
            json_free(data);
            set_error_response(resp, prob.status, prob.message);
            return;
        }
        JsonVal *res = ws_restore(&ws, id, bid, vid, exp_head, has_msg ? msg : NULL, &prob);
        free(msg);
        json_free(data);
        if (!res) set_error_response(resp, prob.status, prob.message);
        else { set_json_response(resp, 201, res); json_free(res); }
        return;
    }

    /* GET /api/versions/<id>/tree */
    if (strcmp(method, "GET") == 0 && match_single_id_route(path, "/api/versions/", "/tree", &id)) {
        char buf_a[32] = {0}, buf_d[32] = {0};
        int64_t against = 0, depth = 5;
        if (get_query_param(query, "against", buf_a, sizeof(buf_a))) parse_int64_str(buf_a, &against);
        if (get_query_param(query, "depth", buf_d, sizeof(buf_d))) parse_int64_str(buf_d, &depth);
        if (depth < 0) depth = 0;
        if (depth > 12) depth = 12;
        JsonVal *res = ws_tree(&ws, id, against, (int)depth, &prob);
        if (!res) set_error_response(resp, prob.status, prob.message);
        else { set_json_response(resp, 200, res); json_free(res); }
        return;
    }

    /* GET /api/nodes/<key> */
    if (strcmp(method, "GET") == 0 && strncmp(path, "/api/nodes/", 11) == 0 && path[11] != '\0') {
        const char *key = path + 11;
        JsonVal *res = ws_inspect(&ws, key, &prob);
        if (!res) set_error_response(resp, prob.status, prob.message);
        else { set_json_response(resp, 200, res); json_free(res); }
        return;
    }

    /* GET /api/files/<id>/analytics */
    if (strcmp(method, "GET") == 0 && match_single_id_route(path, "/api/files/", "/analytics", &id)) {
        JsonVal *res = ws_analytics(&ws, id, cfg->db_path, &prob);
        if (!res) set_error_response(resp, prob.status, prob.message);
        else { set_json_response(resp, 200, res); json_free(res); }
        return;
    }

    /* GET /api/compare */
    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/compare") == 0) {
        char buf_a[32] = {0}, buf_b[32] = {0};
        int64_t a = 0, b = 0;
        if (!get_query_param(query, "a", buf_a, sizeof(buf_a)) || !parse_int64_str(buf_a, &a) ||
            !get_query_param(query, "b", buf_b, sizeof(buf_b)) || !parse_int64_str(buf_b, &b)) {
            set_error_response(resp, 400, "Choose two versions.");
            return;
        }
        JsonVal *res = ws_compare(&ws, a, b, &prob);
        if (!res) set_error_response(resp, prob.status, prob.message);
        else { set_json_response(resp, 200, res); json_free(res); }
        return;
    }

    /* POST /api/compare-preview */
    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/compare-preview") == 0) {
        JsonVal *data = parse_json_body(body, body_len, &prob);
        if (!data) { set_error_response(resp, prob.status, prob.message); return; }
        int64_t vid = 0;
        if (!req_int(data, "version_id", "Original version", &vid, &prob)) {
            json_free(data);
            set_error_response(resp, prob.status, prob.message);
            return;
        }
        ImageRGBA draft = {0};
        if (!extract_draft_pixels(data, &draft, &prob)) {
            json_free(data);
            set_error_response(resp, prob.status, prob.message);
            return;
        }
        json_free(data);

        char *kind = NULL;
        ImageRGBA orig = {0};
        if (!ws_content(&ws, vid, &kind, NULL, NULL, NULL, &orig, &prob)) {
            img_free(&draft);
            set_error_response(resp, prob.status, prob.message);
            return;
        }
        if (!kind || (strcmp(kind, "image") != 0 && strcmp(kind, "city") != 0)) {
            free(kind);
            img_free(&orig);
            img_free(&draft);
            set_error_response(resp, 400, "Choose a photo or city.");
            return;
        }
        free(kind);
        JsonVal *res = ws_compare_images(&orig, &draft, &prob);
        img_free(&orig);
        img_free(&draft);
        if (!res) set_error_response(resp, prob.status, prob.message);
        else { set_json_response(resp, 200, res); json_free(res); }
        return;
    }

    /* POST /api/picture-structure */
    if (strcmp(method, "POST") == 0 && strcmp(path, "/api/picture-structure") == 0) {
        JsonVal *data = parse_json_body(body, body_len, &prob);
        if (!data) { set_error_response(resp, prob.status, prob.message); return; }
        int64_t vid = 0, against = 0;
        if (!req_int(data, "version_id", "Current version", &vid, &prob) ||
            !req_int(data, "against", "Original version", &against, &prob)) {
            json_free(data);
            set_error_response(resp, prob.status, prob.message);
            return;
        }
        ImageRGBA draft = {0};
        bool has_img = (json_obj_get(data, "image") != NULL);
        if (has_img && !extract_draft_pixels(data, &draft, &prob)) {
            json_free(data);
            set_error_response(resp, prob.status, prob.message);
            return;
        }
        json_free(data);
        JsonVal *res = ws_picture_structure(&ws, vid, against, has_img ? &draft : NULL, &prob);
        if (has_img) img_free(&draft);
        if (!res) set_error_response(resp, prob.status, prob.message);
        else { set_json_response(resp, 200, res); json_free(res); }
        return;
    }

    set_error_response(resp, 404, "Not found.");
}

/* ---- Portable TCP HTTP/1.1 Server ---- */

static bool send_all(SockFd sock, const void *data, size_t len) {
    const char *p = (const char *)data;
    size_t sent = 0;
    while (sent < len) {
        int chunk = (len - sent > 65536u) ? 65536 : (int)(len - sent);
        int n = (int)send(sock, p + sent, chunk, 0);
        if (n <= 0) return false;
        sent += (size_t)n;
    }
    return true;
}

static void handle_client(SockFd client, const ServerConfig *cfg) {
    Buf raw;
    buf_init(&raw);

    char tmp[8192];
    size_t hdr_end = 0;
    bool found_hdr = false;

    while (!found_hdr) {
        int n = recv(client, tmp, sizeof(tmp), 0);
        if (n <= 0) { buf_free(&raw); return; }
        if (!buf_append(&raw, tmp, (size_t)n)) { buf_free(&raw); return; }
        const char *marker = (const char *)mem_find(raw.data, raw.len, "\r\n\r\n", 4);
        if (marker) {
            hdr_end = (size_t)(marker - raw.data) + 4;
            found_hdr = true;
            break;
        }
        if (raw.len > 65536u) {
            buf_free(&raw);
            return;
        }
    }

    /* Parse request line and headers */
    char *hdr_str = xstrndup(raw.data, hdr_end);
    if (!hdr_str) { buf_free(&raw); return; }

    char method[16] = {0};
    char target[2048] = {0};
    char content_type[512] = {0};
    char origin[512] = {0};
    char host[256] = {0};
    size_t content_len = 0;

    char *line = hdr_str;
    char *crlf = strstr(line, "\r\n");
    if (crlf) {
        *crlf = '\0';
        sscanf(line, "%15s %2047s", method, target);
        line = crlf + 2;
    }
    while (line && *line) {
        char *next = strstr(line, "\r\n");
        if (next) *next = '\0';
        char *colon = strchr(line, ':');
        if (colon) {
            *colon = '\0';
            char *val = colon + 1;
            while (*val == ' ' || *val == '\t') val++;
            if (ci_strncmp(line, "Content-Length", 15) == 0) {
                content_len = (size_t)strtoull(val, NULL, 10);
            } else if (ci_strncmp(line, "Content-Type", 13) == 0) {
                snprintf(content_type, sizeof(content_type), "%s", val);
            } else if (ci_strncmp(line, "Origin", 7) == 0) {
                snprintf(origin, sizeof(origin), "%s", val);
            } else if (ci_strncmp(line, "Host", 5) == 0) {
                snprintf(host, sizeof(host), "%s", val);
            }
        }
        if (!next) break;
        line = next + 2;
    }
    free(hdr_str);

    if (content_len > MAX_REQUEST_BODY) {
        HttpResponse resp;
        set_error_response(&resp, 413, "Request payload exceeds 24 MiB.");
        char head[512];
        int hlen = snprintf(head, sizeof(head),
            "HTTP/1.1 413 Payload Too Large\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
            resp.content_type, resp.body_len);
        send_all(client, head, (size_t)hlen);
        send_all(client, resp.body, resp.body_len);
        http_response_free(&resp);
        buf_free(&raw);
        return;
    }

    while (raw.len - hdr_end < content_len) {
        int n = (int)recv(client, tmp, sizeof(tmp), 0);
        if (n <= 0) break;
        if (!buf_append(&raw, tmp, (size_t)n)) break;
    }

    const uint8_t *body_ptr = (const uint8_t *)(raw.data + hdr_end);
    size_t actual_body = raw.len >= hdr_end + content_len ? content_len : (raw.len - hdr_end);

    HttpResponse resp;
    Problem prob;
    problem_clear(&prob);
    Store *store = store_open(cfg->db_path, &prob);
    if (!store) {
        set_error_response(&resp, 500, prob.message);
    } else {
        http_dispatch(cfg, store, method, target, content_type, origin, host, body_ptr, actual_body, &resp);
        store_close(store);
    }

    char head[1024];
    int hlen = snprintf(head, sizeof(head),
        "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n%sConnection: close\r\n\r\n",
        resp.status, status_text(resp.status), resp.content_type, resp.body_len, resp.extra_headers);
    send_all(client, head, (size_t)hlen);
    if (resp.body_len > 0) send_all(client, resp.body, resp.body_len);

    http_response_free(&resp);
    buf_free(&raw);
}

#ifdef _WIN32
static volatile BOOL g_running = TRUE;

static BOOL WINAPI ctrl_handler(DWORD type) {
    (void)type;
    g_running = FALSE;
    return TRUE;
}
#else
static volatile sig_atomic_t g_running = 1;

static void sig_handler(int sig) {
    (void)sig;
    g_running = 0;
}
#endif

int http_serve(const ServerConfig *cfg) {
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        fprintf(stderr, "WSAStartup failed\n");
        return 1;
    }
    SetConsoleCtrlHandler(ctrl_handler, TRUE);
#else
    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);
#endif

    SockFd srv = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (srv == INVALID_SOCK) {
        fprintf(stderr, "socket() failed\n");
#ifdef _WIN32
        WSACleanup();
#endif
        return 1;
    }

    int opt = 1;
#ifdef _WIN32
    setsockopt(srv, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&opt, sizeof(opt));
#else
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#endif

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(cfg->bind_any ? INADDR_ANY : INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)cfg->port);

    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) == SOCK_ERR) {
        fprintf(stderr, "bind() failed on %s:%d\n", cfg->bind_any ? "0.0.0.0" : "127.0.0.1", cfg->port);
        sock_close(srv);
#ifdef _WIN32
        WSACleanup();
#endif
        return 1;
    }
    if (listen(srv, 64) == SOCK_ERR) {
        fprintf(stderr, "listen() failed\n");
        sock_close(srv);
#ifdef _WIN32
        WSACleanup();
#endif
        return 1;
    }

    printf("Chronova C backend listening on http://%s:%d\n",
           cfg->bind_any ? "0.0.0.0" : "127.0.0.1", cfg->port);
    printf("Root: %s\nWeb UI: %s\nDatabase: %s\n",
           cfg->root_dir, cfg->web_dir[0] ? cfg->web_dir : "(default templates)", cfg->db_path);
    fflush(stdout);

    while (g_running) {
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(srv, &fds);
        struct timeval tv = { 0, 250000 };
        int ready = select((int)srv + 1, &fds, NULL, NULL, &tv);
        if (ready <= 0) continue;

        SockFd client = accept(srv, NULL, NULL);
        if (client == INVALID_SOCK) continue;
        handle_client(client, cfg);
        sock_close(client);
    }

    sock_close(srv);
#ifdef _WIN32
    WSACleanup();
#endif
    return 0;
}
