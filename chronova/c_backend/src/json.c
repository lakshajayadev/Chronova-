#include "json.h"
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static JsonVal *alloc_val(JsonType t) {
    JsonVal *v = (JsonVal *)calloc(1, sizeof(JsonVal));
    if (v) v->type = t;
    return v;
}

JsonVal *json_null(void) { return alloc_val(JSON_NULL); }

JsonVal *json_bool(bool b) {
    JsonVal *v = alloc_val(JSON_BOOL);
    if (v) v->u.boolean = b;
    return v;
}

JsonVal *json_int(int64_t val) {
    JsonVal *v = alloc_val(JSON_INT);
    if (v) v->u.integer = val;
    return v;
}

JsonVal *json_double(double d) {
    JsonVal *v = alloc_val(JSON_DOUBLE);
    if (v) v->u.number = d;
    return v;
}

JsonVal *json_str_len(const char *s, size_t len) {
    JsonVal *v = alloc_val(JSON_STRING);
    if (!v) return NULL;
    v->u.str.ptr = (char *)malloc(len + 1);
    if (!v->u.str.ptr) { free(v); return NULL; }
    if (len > 0 && s) memcpy(v->u.str.ptr, s, len);
    v->u.str.ptr[len] = '\0';
    v->u.str.len = len;
    return v;
}

JsonVal *json_str(const char *s) {
    if (!s) return json_null();
    return json_str_len(s, strlen(s));
}

JsonVal *json_arr(void) { return alloc_val(JSON_ARRAY); }
JsonVal *json_obj(void) { return alloc_val(JSON_OBJECT); }

bool json_arr_push(JsonVal *arr, JsonVal *item) {
    if (!arr || arr->type != JSON_ARRAY || !item) return false;
    if (arr->u.arr.count == arr->u.arr.cap) {
        size_t ncap = arr->u.arr.cap ? arr->u.arr.cap * 2 : 8;
        JsonVal **ni = (JsonVal **)realloc(arr->u.arr.items, ncap * sizeof(JsonVal *));
        if (!ni) return false;
        arr->u.arr.items = ni;
        arr->u.arr.cap = ncap;
    }
    arr->u.arr.items[arr->u.arr.count++] = item;
    return true;
}

bool json_obj_set(JsonVal *obj, const char *key, JsonVal *val) {
    if (!obj || obj->type != JSON_OBJECT || !key || !val) return false;
    for (size_t i = 0; i < obj->u.obj.count; i++) {
        if (strcmp(obj->u.obj.entries[i].key, key) == 0) {
            json_free(obj->u.obj.entries[i].val);
            obj->u.obj.entries[i].val = val;
            return true;
        }
    }
    if (obj->u.obj.count == obj->u.obj.cap) {
        size_t ncap = obj->u.obj.cap ? obj->u.obj.cap * 2 : 8;
        JsonKV *ne = (JsonKV *)realloc(obj->u.obj.entries, ncap * sizeof(JsonKV));
        if (!ne) return false;
        obj->u.obj.entries = ne;
        obj->u.obj.cap = ncap;
    }
    char *kcopy = xstrdup(key);
    if (!kcopy) return false;
    obj->u.obj.entries[obj->u.obj.count].key = kcopy;
    obj->u.obj.entries[obj->u.obj.count].val = val;
    obj->u.obj.count++;
    return true;
}

JsonVal *json_obj_get(const JsonVal *obj, const char *key) {
    if (!obj || obj->type != JSON_OBJECT || !key) return NULL;
    for (size_t i = 0; i < obj->u.obj.count; i++) {
        if (strcmp(obj->u.obj.entries[i].key, key) == 0) {
            return obj->u.obj.entries[i].val;
        }
    }
    return NULL;
}

const char *json_obj_get_str(const JsonVal *obj, const char *key, size_t *out_len) {
    JsonVal *v = json_obj_get(obj, key);
    if (!v || v->type != JSON_STRING) return NULL;
    if (out_len) *out_len = v->u.str.len;
    return v->u.str.ptr;
}

bool json_obj_get_int(const JsonVal *obj, const char *key, int64_t *out_val) {
    JsonVal *v = json_obj_get(obj, key);
    if (!v || v->type != JSON_INT) return false;
    if (out_val) *out_val = v->u.integer;
    return true;
}

void json_free(JsonVal *v) {
    if (!v) return;
    switch (v->type) {
        case JSON_STRING:
            free(v->u.str.ptr);
            break;
        case JSON_ARRAY:
            for (size_t i = 0; i < v->u.arr.count; i++) json_free(v->u.arr.items[i]);
            free(v->u.arr.items);
            break;
        case JSON_OBJECT:
            for (size_t i = 0; i < v->u.obj.count; i++) {
                free(v->u.obj.entries[i].key);
                json_free(v->u.obj.entries[i].val);
            }
            free(v->u.obj.entries);
            break;
        default:
            break;
    }
    free(v);
}

JsonVal *json_clone(const JsonVal *v) {
    if (!v) return NULL;
    switch (v->type) {
        case JSON_NULL: return json_null();
        case JSON_BOOL: return json_bool(v->u.boolean);
        case JSON_INT: return json_int(v->u.integer);
        case JSON_DOUBLE: return json_double(v->u.number);
        case JSON_STRING: return json_str_len(v->u.str.ptr, v->u.str.len);
        case JSON_ARRAY: {
            JsonVal *a = json_arr();
            if (!a) return NULL;
            for (size_t i = 0; i < v->u.arr.count; i++) {
                JsonVal *c = json_clone(v->u.arr.items[i]);
                if (!c || !json_arr_push(a, c)) { json_free(c); json_free(a); return NULL; }
            }
            return a;
        }
        case JSON_OBJECT: {
            JsonVal *o = json_obj();
            if (!o) return NULL;
            for (size_t i = 0; i < v->u.obj.count; i++) {
                JsonVal *c = json_clone(v->u.obj.entries[i].val);
                if (!c || !json_obj_set(o, v->u.obj.entries[i].key, c)) {
                    json_free(c); json_free(o); return NULL;
                }
            }
            return o;
        }
    }
    return NULL;
}

/* ---- Parser ---- */

typedef struct {
    const char *p;
    const char *end;
} Parser;

static void skip_ws(Parser *ps) {
    while (ps->p < ps->end) {
        char c = *ps->p;
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') ps->p++;
        else break;
    }
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool parse_hex4(Parser *ps, uint32_t *out) {
    if (ps->p + 4 > ps->end) return false;
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        int h = hex_val(ps->p[i]);
        if (h < 0) return false;
        v = (v << 4) | (uint32_t)h;
    }
    ps->p += 4;
    *out = v;
    return true;
}

static bool append_utf8(Buf *b, uint32_t cp) {
    char tmp[4];
    size_t n = 0;
    if (cp <= 0x7F) {
        tmp[0] = (char)cp;
        n = 1;
    } else if (cp <= 0x7FF) {
        tmp[0] = (char)(0xC0 | (cp >> 6));
        tmp[1] = (char)(0x80 | (cp & 0x3F));
        n = 2;
    } else if (cp <= 0xFFFF) {
        tmp[0] = (char)(0xE0 | (cp >> 12));
        tmp[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        tmp[2] = (char)(0x80 | (cp & 0x3F));
        n = 3;
    } else if (cp <= 0x10FFFF) {
        tmp[0] = (char)(0xF0 | (cp >> 18));
        tmp[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        tmp[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        tmp[3] = (char)(0x80 | (cp & 0x3F));
        n = 4;
    } else {
        return false;
    }
    return buf_append(b, tmp, n);
}

static bool parse_raw_string(Parser *ps, char **out_s, size_t *out_len) {
    if (ps->p >= ps->end || *ps->p != '"') return false;
    ps->p++;
    Buf b;
    buf_init(&b);
    while (ps->p < ps->end) {
        unsigned char c = (unsigned char)*ps->p++;
        if (c == '"') {
            *out_s = buf_detach(&b, out_len);
            return *out_s != NULL;
        }
        if (c < 0x20) {
            buf_free(&b);
            return false;
        }
        if (c == '\\') {
            if (ps->p >= ps->end) { buf_free(&b); return false; }
            char esc = *ps->p++;
            switch (esc) {
                case '"':  if (!buf_append_char(&b, '"')) goto fail; break;
                case '\\': if (!buf_append_char(&b, '\\')) goto fail; break;
                case '/':  if (!buf_append_char(&b, '/')) goto fail; break;
                case 'b':  if (!buf_append_char(&b, '\b')) goto fail; break;
                case 'f':  if (!buf_append_char(&b, '\f')) goto fail; break;
                case 'n':  if (!buf_append_char(&b, '\n')) goto fail; break;
                case 'r':  if (!buf_append_char(&b, '\r')) goto fail; break;
                case 't':  if (!buf_append_char(&b, '\t')) goto fail; break;
                case 'u': {
                    uint32_t cp = 0;
                    if (!parse_hex4(ps, &cp)) goto fail;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (ps->p + 2 <= ps->end && ps->p[0] == '\\' && ps->p[1] == 'u') {
                            ps->p += 2;
                            uint32_t low = 0;
                            if (!parse_hex4(ps, &low) || low < 0xDC00 || low > 0xDFFF) goto fail;
                            cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                        } else {
                            goto fail;
                        }
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        goto fail;
                    }
                    if (!append_utf8(&b, cp)) goto fail;
                    break;
                }
                default:
                    goto fail;
            }
        } else {
            if (!buf_append_char(&b, (char)c)) goto fail;
        }
    }
fail:
    buf_free(&b);
    return false;
}

static JsonVal *parse_value(Parser *ps, int depth);

static JsonVal *parse_number(Parser *ps) {
    const char *start = ps->p;
    if (*ps->p == '-') ps->p++;
    if (ps->p >= ps->end || !isdigit((unsigned char)*ps->p)) return NULL;
    if (*ps->p == '0') {
        ps->p++;
    } else {
        while (ps->p < ps->end && isdigit((unsigned char)*ps->p)) ps->p++;
    }
    bool is_float = false;
    if (ps->p < ps->end && *ps->p == '.') {
        is_float = true;
        ps->p++;
        if (ps->p >= ps->end || !isdigit((unsigned char)*ps->p)) return NULL;
        while (ps->p < ps->end && isdigit((unsigned char)*ps->p)) ps->p++;
    }
    if (ps->p < ps->end && (*ps->p == 'e' || *ps->p == 'E')) {
        is_float = true;
        ps->p++;
        if (ps->p < ps->end && (*ps->p == '+' || *ps->p == '-')) ps->p++;
        if (ps->p >= ps->end || !isdigit((unsigned char)*ps->p)) return NULL;
        while (ps->p < ps->end && isdigit((unsigned char)*ps->p)) ps->p++;
    }
    size_t n = (size_t)(ps->p - start);
    char *tmp = xstrndup(start, n);
    if (!tmp) return NULL;
    JsonVal *res = NULL;
    if (!is_float) {
        errno = 0;
        char *ep = NULL;
        long long iv = strtoll(tmp, &ep, 10);
        if (errno == 0 && ep == tmp + n) {
            res = json_int((int64_t)iv);
        } else {
            is_float = true;
        }
    }
    if (is_float) {
        errno = 0;
        char *ep = NULL;
        double dv = strtod(tmp, &ep);
        if (ep == tmp + n && isfinite(dv)) {
            res = json_double(dv);
        }
    }
    free(tmp);
    return res;
}

static JsonVal *parse_value(Parser *ps, int depth) {
    if (depth > 256) return NULL;
    skip_ws(ps);
    if (ps->p >= ps->end) return NULL;
    char c = *ps->p;
    if (c == 'n') {
        if (ps->p + 4 <= ps->end && memcmp(ps->p, "null", 4) == 0) {
            ps->p += 4;
            return json_null();
        }
        return NULL;
    }
    if (c == 't') {
        if (ps->p + 4 <= ps->end && memcmp(ps->p, "true", 4) == 0) {
            ps->p += 4;
            return json_bool(true);
        }
        return NULL;
    }
    if (c == 'f') {
        if (ps->p + 5 <= ps->end && memcmp(ps->p, "false", 5) == 0) {
            ps->p += 5;
            return json_bool(false);
        }
        return NULL;
    }
    if (c == '"') {
        char *s = NULL;
        size_t slen = 0;
        if (!parse_raw_string(ps, &s, &slen)) return NULL;
        JsonVal *v = json_str_len(s, slen);
        free(s);
        return v;
    }
    if (c == '[') {
        ps->p++;
        JsonVal *arr = json_arr();
        if (!arr) return NULL;
        skip_ws(ps);
        if (ps->p < ps->end && *ps->p == ']') {
            ps->p++;
            return arr;
        }
        while (1) {
            JsonVal *item = parse_value(ps, depth + 1);
            if (!item || !json_arr_push(arr, item)) {
                json_free(item);
                json_free(arr);
                return NULL;
            }
            skip_ws(ps);
            if (ps->p >= ps->end) { json_free(arr); return NULL; }
            if (*ps->p == ']') { ps->p++; return arr; }
            if (*ps->p != ',') { json_free(arr); return NULL; }
            ps->p++;
        }
    }
    if (c == '{') {
        ps->p++;
        JsonVal *obj = json_obj();
        if (!obj) return NULL;
        skip_ws(ps);
        if (ps->p < ps->end && *ps->p == '}') {
            ps->p++;
            return obj;
        }
        while (1) {
            skip_ws(ps);
            char *k = NULL;
            size_t klen = 0;
            if (!parse_raw_string(ps, &k, &klen)) { json_free(obj); return NULL; }
            skip_ws(ps);
            if (ps->p >= ps->end || *ps->p != ':') { free(k); json_free(obj); return NULL; }
            ps->p++;
            JsonVal *val = parse_value(ps, depth + 1);
            if (!val || !json_obj_set(obj, k, val)) {
                free(k);
                json_free(val);
                json_free(obj);
                return NULL;
            }
            free(k);
            skip_ws(ps);
            if (ps->p >= ps->end) { json_free(obj); return NULL; }
            if (*ps->p == '}') { ps->p++; return obj; }
            if (*ps->p != ',') { json_free(obj); return NULL; }
            ps->p++;
        }
    }
    if (c == '-' || isdigit((unsigned char)c)) {
        return parse_number(ps);
    }
    return NULL;
}

JsonVal *json_parse(const char *text, size_t len) {
    if (!text) return NULL;
    Parser ps = { text, text + len };
    JsonVal *v = parse_value(&ps, 0);
    if (!v) return NULL;
    skip_ws(&ps);
    if (ps.p != ps.end) {
        json_free(v);
        return NULL;
    }
    return v;
}

/* ---- Serializer ---- */

static bool emit_json_str(Buf *b, const char *s, size_t len) {
    static const char hex[] = "0123456789abcdef";
    if (!buf_append_char(b, '"')) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
            case '"':  if (!buf_append(b, "\\\"", 2)) return false; break;
            case '\\': if (!buf_append(b, "\\\\", 2)) return false; break;
            case '\b': if (!buf_append(b, "\\b", 2)) return false; break;
            case '\f': if (!buf_append(b, "\\f", 2)) return false; break;
            case '\n': if (!buf_append(b, "\\n", 2)) return false; break;
            case '\r': if (!buf_append(b, "\\r", 2)) return false; break;
            case '\t': if (!buf_append(b, "\\t", 2)) return false; break;
            default:
                if (c < 0x20) {
                    char esc[6] = { '\\', 'u', '0', '0', hex[(c >> 4) & 0xF], hex[c & 0xF] };
                    if (!buf_append(b, esc, 6)) return false;
                } else {
                    if (!buf_append_char(b, (char)c)) return false;
                }
                break;
        }
    }
    return buf_append_char(b, '"');
}

static int cmp_kv_ptr(const void *a, const void *b) {
    const JsonKV *ka = *(const JsonKV *const *)a;
    const JsonKV *kb = *(const JsonKV *const *)b;
    return strcmp(ka->key, kb->key);
}

static bool emit_json_val(Buf *b, const JsonVal *v, bool canonical) {
    if (!v) return buf_append_str(b, "null");
    switch (v->type) {
        case JSON_NULL:
            return buf_append_str(b, "null");
        case JSON_BOOL:
            return buf_append_str(b, v->u.boolean ? "true" : "false");
        case JSON_INT: {
            char num[32];
            snprintf(num, sizeof(num), "%lld", (long long)v->u.integer);
            return buf_append_str(b, num);
        }
        case JSON_DOUBLE: {
            char num[64];
            if (!isfinite(v->u.number)) return buf_append_str(b, "null");
            snprintf(num, sizeof(num), "%.17g", v->u.number);
            return buf_append_str(b, num);
        }
        case JSON_STRING:
            return emit_json_str(b, v->u.str.ptr, v->u.str.len);
        case JSON_ARRAY: {
            if (!buf_append_char(b, '[')) return false;
            for (size_t i = 0; i < v->u.arr.count; i++) {
                if (i > 0 && !buf_append_char(b, ',')) return false;
                if (!emit_json_val(b, v->u.arr.items[i], canonical)) return false;
            }
            return buf_append_char(b, ']');
        }
        case JSON_OBJECT: {
            if (!buf_append_char(b, '{')) return false;
            size_t n = v->u.obj.count;
            if (n > 0) {
                const JsonKV **order = (const JsonKV **)malloc(n * sizeof(JsonKV *));
                if (!order) return false;
                for (size_t i = 0; i < n; i++) order[i] = &v->u.obj.entries[i];
                if (canonical && n > 1) {
                    qsort(order, n, sizeof(JsonKV *), cmp_kv_ptr);
                }
                for (size_t i = 0; i < n; i++) {
                    if (i > 0 && !buf_append_char(b, ',')) { free(order); return false; }
                    if (!emit_json_str(b, order[i]->key, strlen(order[i]->key)) ||
                        !buf_append_char(b, ':') ||
                        !emit_json_val(b, order[i]->val, canonical)) {
                        free(order);
                        return false;
                    }
                }
                free(order);
            }
            return buf_append_char(b, '}');
        }
    }
    return false;
}

char *json_stringify(const JsonVal *v, bool canonical, size_t *out_len) {
    Buf b;
    buf_init(&b);
    if (!emit_json_val(&b, v, canonical)) {
        buf_free(&b);
        return NULL;
    }
    return buf_detach(&b, out_len);
}
