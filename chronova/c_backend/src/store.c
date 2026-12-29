#include "store.h"
#include "sha256.h"
#include "sqlite3.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#endif

static uint64_t fnv1a(const char *s) {
    uint64_t h = 14695981039346656037ULL;
    while (*s) {
        h ^= (unsigned char)*s++;
        h *= 1099511628211ULL;
    }
    return h;
}

void strmap_init(StrMap *m, size_t initial_buckets) {
    m->bucket_count = initial_buckets ? initial_buckets : 64;
    m->buckets = (MapEntry **)calloc(m->bucket_count, sizeof(MapEntry *));
    m->count = 0;
}

void strmap_free(StrMap *m, void (*free_val)(void *)) {
    if (!m || !m->buckets) return;
    for (size_t i = 0; i < m->bucket_count; i++) {
        MapEntry *e = m->buckets[i];
        while (e) {
            MapEntry *next = e->next;
            free(e->key);
            if (free_val && e->val) free_val(e->val);
            free(e);
            e = next;
        }
    }
    free(m->buckets);
    m->buckets = NULL;
    m->bucket_count = 0;
    m->count = 0;
}

static void strmap_rehash(StrMap *m, size_t new_buckets) {
    MapEntry **nb = (MapEntry **)calloc(new_buckets, sizeof(MapEntry *));
    if (!nb) return;
    for (size_t i = 0; i < m->bucket_count; i++) {
        MapEntry *e = m->buckets[i];
        while (e) {
            MapEntry *next = e->next;
            size_t idx = (size_t)(e->hash % new_buckets);
            e->next = nb[idx];
            nb[idx] = e;
            e = next;
        }
    }
    free(m->buckets);
    m->buckets = nb;
    m->bucket_count = new_buckets;
}

bool strmap_put(StrMap *m, const char *key, void *val, size_t len, void (*free_val)(void *)) {
    if (!m->buckets) strmap_init(m, 64);
    if (m->count * 4 >= m->bucket_count * 3) {
        strmap_rehash(m, m->bucket_count * 2);
    }
    uint64_t h = fnv1a(key);
    size_t idx = (size_t)(h % m->bucket_count);
    for (MapEntry *e = m->buckets[idx]; e; e = e->next) {
        if (e->hash == h && strcmp(e->key, key) == 0) {
            if (free_val && e->val && e->val != val) free_val(e->val);
            e->val = val;
            e->len = len;
            return true;
        }
    }
    MapEntry *ne = (MapEntry *)malloc(sizeof(MapEntry));
    if (!ne) return false;
    ne->key = xstrdup(key);
    if (!ne->key) { free(ne); return false; }
    ne->val = val;
    ne->len = len;
    ne->hash = h;
    ne->next = m->buckets[idx];
    m->buckets[idx] = ne;
    m->count++;
    return true;
}

MapEntry *strmap_get(const StrMap *m, const char *key) {
    if (!m || !m->buckets || !key) return NULL;
    uint64_t h = fnv1a(key);
    size_t idx = (size_t)(h % m->bucket_count);
    for (MapEntry *e = m->buckets[idx]; e; e = e->next) {
        if (e->hash == h && strcmp(e->key, key) == 0) return e;
    }
    return NULL;
}

bool strmap_contains(const StrMap *m, const char *key) {
    return strmap_get(m, key) != NULL;
}

bool strmap_del(StrMap *m, const char *key, void (*free_val)(void *)) {
    if (!m || !m->buckets || !key) return false;
    uint64_t h = fnv1a(key);
    size_t idx = (size_t)(h % m->bucket_count);
    MapEntry **prev = &m->buckets[idx];
    while (*prev) {
        MapEntry *e = *prev;
        if (e->hash == h && strcmp(e->key, key) == 0) {
            *prev = e->next;
            free(e->key);
            if (free_val && e->val) free_val(e->val);
            free(e);
            m->count--;
            return true;
        }
        prev = &e->next;
    }
    return false;
}

static void ensure_parent_dirs(const char *path) {
    if (!path || strcmp(path, ":memory:") == 0) return;
    char *copy = xstrdup(path);
    if (!copy) return;
    for (char *p = copy; *p; p++) {
        if (*p == '/' || *p == '\\') {
            char saved = *p;
            *p = '\0';
            if (strlen(copy) > 0 && !(strlen(copy) == 2 && copy[1] == ':')) {
#ifdef _WIN32
                CreateDirectoryA(copy, NULL);
#else
                mkdir(copy, 0755);
#endif
            }
            *p = saved;
        }
    }
    free(copy);
}

static const char *SCHEMA_SQL =
    "PRAGMA foreign_keys = ON;\n"
    "CREATE TABLE IF NOT EXISTS chunks (\n"
    "    id TEXT PRIMARY KEY, payload BLOB NOT NULL\n"
    ");\n"
    "CREATE TABLE IF NOT EXISTS nodes (\n"
    "    id TEXT PRIMARY KEY, data TEXT NOT NULL\n"
    ");\n"
    "CREATE TABLE IF NOT EXISTS files (\n"
    "    id INTEGER PRIMARY KEY, name TEXT NOT NULL, kind TEXT NOT NULL,\n"
    "    original_size INTEGER NOT NULL, created_at TEXT NOT NULL\n"
    ");\n"
    "CREATE TABLE IF NOT EXISTS branches (\n"
    "    id INTEGER PRIMARY KEY, file_id INTEGER NOT NULL REFERENCES files(id),\n"
    "    name TEXT NOT NULL, head INTEGER REFERENCES versions(id),\n"
    "    UNIQUE(file_id, name)\n"
    ");\n"
    "CREATE TABLE IF NOT EXISTS versions (\n"
    "    id INTEGER PRIMARY KEY, file_id INTEGER NOT NULL REFERENCES files(id),\n"
    "    branch_id INTEGER NOT NULL REFERENCES branches(id),\n"
    "    parent_id INTEGER REFERENCES versions(id), root TEXT REFERENCES nodes(id),\n"
    "    raw_size INTEGER NOT NULL, message TEXT NOT NULL, created_at TEXT NOT NULL\n"
    ");\n"
    "CREATE INDEX IF NOT EXISTS versions_file ON versions(file_id);\n";

Store *store_open(const char *path, Problem *prob) {
    const char *db_path = path ? path : ":memory:";
    ensure_parent_dirs(db_path);
    Store *s = (Store *)calloc(1, sizeof(Store));
    if (!s) {
        problem_set(prob, 500, "Out of memory opening store.");
        return NULL;
    }
    strmap_init(&s->nodes, 256);
    strmap_init(&s->chunks, 256);

    int rc = sqlite3_open(db_path, &s->db);
    if (rc != SQLITE_OK) {
        problem_set(prob, 500, s->db ? sqlite3_errmsg(s->db) : "Failed to open SQLite database.");
        store_close(s);
        return NULL;
    }
    sqlite3_busy_timeout(s->db, 15000);

    char *err = NULL;
    rc = sqlite3_exec(s->db, SCHEMA_SQL, NULL, NULL, &err);
    if (rc != SQLITE_OK) {
        problem_set(prob, 500, err ? err : "Failed to initialize schema.");
        sqlite3_free(err);
        store_close(s);
        return NULL;
    }
    return s;
}

Store *store_open_preview(Store *base) {
    Store *s = (Store *)calloc(1, sizeof(Store));
    if (!s) return NULL;
    s->base = base;
    strmap_init(&s->nodes, 128);
    strmap_init(&s->chunks, 128);
    return s;
}

void store_close(Store *s) {
    if (!s) return;
    if (s->db) sqlite3_close(s->db);
    strmap_free(&s->nodes, free);
    strmap_free(&s->chunks, free);
    free(s);
}

bool store_put_chunk(Store *s, const uint8_t *payload, size_t len, char out_key[65], Problem *prob) {
    if (!s) return false;
    sha256_hex(payload ? payload : (const uint8_t *)"", len, out_key);

    if (!s->base) {
        sqlite3_stmt *stmt = NULL;
        if (sqlite3_prepare_v2(s->db, "INSERT OR IGNORE INTO chunks VALUES (?, ?)", -1, &stmt, NULL) != SQLITE_OK) {
            problem_set(prob, 500, sqlite3_errmsg(s->db));
            return false;
        }
        sqlite3_bind_text(stmt, 1, out_key, -1, SQLITE_STATIC);
        sqlite3_bind_blob(stmt, 2, payload ? payload : (const void *)"", (int)len, SQLITE_STATIC);
        int rc = sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        if (rc != SQLITE_DONE) {
            problem_set(prob, 500, sqlite3_errmsg(s->db));
            return false;
        }
    }

    if (!strmap_contains(&s->chunks, out_key)) {
        uint8_t *copy = (uint8_t *)malloc(len ? len : 1);
        if (!copy) { problem_set(prob, 500, "Out of memory"); return false; }
        if (len > 0 && payload) memcpy(copy, payload, len);
        strmap_put(&s->chunks, out_key, copy, len, free);
    }
    return true;
}

bool store_chunk(Store *s, const char *key, const uint8_t **out_data, size_t *out_len, Problem *prob) {
    if (!s || !key) {
        problem_set(prob, 404, "Missing chunk.");
        return false;
    }
    MapEntry *e = strmap_get(&s->chunks, key);
    if (e) {
        *out_data = (const uint8_t *)e->val;
        *out_len = e->len;
        return true;
    }
    if (s->base) {
        return store_chunk(s->base, key, out_data, out_len, prob);
    }

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(s->db, "SELECT payload FROM chunks WHERE id=?", -1, &stmt, NULL) != SQLITE_OK) {
        problem_set(prob, 500, sqlite3_errmsg(s->db));
        return false;
    }
    sqlite3_bind_text(stmt, 1, key, -1, SQLITE_STATIC);
    int rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        problem_set(prob, 404, "Missing chunk");
        return false;
    }
    const void *blob = sqlite3_column_blob(stmt, 0);
    int blen = sqlite3_column_bytes(stmt, 0);
    char check[65];
    sha256_hex(blob ? blob : "", (size_t)blen, check);
    if (strcmp(check, key) != 0) {
        sqlite3_finalize(stmt);
        problem_set(prob, 500, "Chunk integrity check failed");
        return false;
    }
    uint8_t *copy = (uint8_t *)malloc(blen > 0 ? (size_t)blen : 1);
    if (!copy) {
        sqlite3_finalize(stmt);
        problem_set(prob, 500, "Out of memory");
        return false;
    }
    if (blen > 0 && blob) memcpy(copy, blob, (size_t)blen);
    sqlite3_finalize(stmt);

    strmap_put(&s->chunks, key, copy, (size_t)blen, free);
    *out_data = copy;
    *out_len = (size_t)blen;
    return true;
}

bool store_put_node(Store *s, const JsonVal *node, char out_key[65], Problem *prob) {
    if (!s || !node) return false;
    size_t dlen = 0;
    char *data = json_stringify(node, true, &dlen);
    if (!data) {
        problem_set(prob, 500, "Out of memory encoding node.");
        return false;
    }
    sha256_hex(data, dlen, out_key);

    if (!s->base) {
        sqlite3_stmt *stmt = NULL;
        if (sqlite3_prepare_v2(s->db, "INSERT OR IGNORE INTO nodes VALUES (?, ?)", -1, &stmt, NULL) != SQLITE_OK) {
            free(data);
            problem_set(prob, 500, sqlite3_errmsg(s->db));
            return false;
        }
        sqlite3_bind_text(stmt, 1, out_key, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 2, data, (int)dlen, SQLITE_STATIC);
        int rc = sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        if (rc != SQLITE_DONE) {
            free(data);
            problem_set(prob, 500, sqlite3_errmsg(s->db));
            return false;
        }
    }

    if (!strmap_contains(&s->nodes, out_key)) {
        strmap_put(&s->nodes, out_key, data, dlen, free);
    } else {
        free(data);
    }
    return true;
}

bool store_node_raw(Store *s, const char *key, const char **out_json, size_t *out_len, Problem *prob) {
    if (!s || !key || !key[0]) {
        problem_set(prob, 404, "Node not found.");
        return false;
    }
    MapEntry *e = strmap_get(&s->nodes, key);
    if (e) {
        *out_json = (const char *)e->val;
        if (out_len) *out_len = e->len;
        return true;
    }
    if (s->base) {
        return store_node_raw(s->base, key, out_json, out_len, prob);
    }

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(s->db, "SELECT data FROM nodes WHERE id=?", -1, &stmt, NULL) != SQLITE_OK) {
        problem_set(prob, 500, sqlite3_errmsg(s->db));
        return false;
    }
    sqlite3_bind_text(stmt, 1, key, -1, SQLITE_STATIC);
    int rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        problem_set(prob, 404, "Node not found.");
        return false;
    }
    const char *txt = (const char *)sqlite3_column_text(stmt, 0);
    int tlen = sqlite3_column_bytes(stmt, 0);
    char check[65];
    sha256_hex(txt ? txt : "", (size_t)tlen, check);
    if (strcmp(check, key) != 0) {
        sqlite3_finalize(stmt);
        problem_set(prob, 500, "Node integrity check failed");
        return false;
    }
    char *copy = xstrndup(txt ? txt : "", (size_t)tlen);
    sqlite3_finalize(stmt);
    if (!copy) {
        problem_set(prob, 500, "Out of memory");
        return false;
    }
    strmap_put(&s->nodes, key, copy, (size_t)tlen, free);
    *out_json = copy;
    if (out_len) *out_len = (size_t)tlen;
    return true;
}

JsonVal *store_node(Store *s, const char *key, Problem *prob) {
    const char *raw = NULL;
    size_t len = 0;
    if (!store_node_raw(s, key, &raw, &len, prob)) return NULL;
    JsonVal *v = json_parse(raw, len);
    if (!v) {
        problem_set(prob, 500, "Corrupt node JSON.");
    }
    return v;
}

bool store_reachable(Store *s, const char *root, StrMap *out_nodes, StrMap *out_chunks, Problem *prob) {
    if (!root || !root[0]) return true;

    size_t cap = 64, sp = 0;
    char **stack = (char **)malloc(cap * sizeof(char *));
    if (!stack) { problem_set(prob, 500, "Out of memory"); return false; }
    stack[sp++] = xstrdup(root);

    bool ok = true;
    while (sp > 0) {
        char *key = stack[--sp];
        if (!key || strmap_contains(out_nodes, key)) {
            free(key);
            continue;
        }
        strmap_put(out_nodes, key, NULL, 0, NULL);

        JsonVal *node = store_node(s, key, prob);
        free(key);
        if (!node) { ok = false; break; }

        const char *chunk = json_obj_get_str(node, "chunk", NULL);
        if (chunk) {
            strmap_put(out_chunks, chunk, NULL, 0, NULL);
        } else {
            JsonVal *children = json_obj_get(node, "children");
            if (children && children->type == JSON_ARRAY) {
                for (size_t i = 0; i < children->u.arr.count; i++) {
                    JsonVal *ch = children->u.arr.items[i];
                    if (ch && ch->type == JSON_STRING) {
                        if (sp == cap) {
                            cap *= 2;
                            char **ns = (char **)realloc(stack, cap * sizeof(char *));
                            if (!ns) { ok = false; break; }
                            stack = ns;
                        }
                        stack[sp++] = xstrdup(ch->u.str.ptr);
                    }
                }
            }
        }
        json_free(node);
        if (!ok) break;
    }

    for (size_t i = 0; i < sp; i++) free(stack[i]);
    free(stack);
    return ok;
}

bool store_prune_unreferenced(Store *s, Problem *prob) {
    if (!s || s->base) return true;
    StrMap keep_nodes, keep_chunks;
    strmap_init(&keep_nodes, 256);
    strmap_init(&keep_chunks, 256);

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(s->db, "SELECT root FROM versions", -1, &stmt, NULL) != SQLITE_OK) {
        problem_set(prob, 500, sqlite3_errmsg(s->db));
        strmap_free(&keep_nodes, NULL);
        strmap_free(&keep_chunks, NULL);
        return false;
    }
    bool ok = true;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        const char *root = (const char *)sqlite3_column_text(stmt, 0);
        if (root && root[0]) {
            if (!store_reachable(s, root, &keep_nodes, &keep_chunks, prob)) {
                ok = false;
                break;
            }
        }
    }
    sqlite3_finalize(stmt);
    if (!ok) {
        strmap_free(&keep_nodes, NULL);
        strmap_free(&keep_chunks, NULL);
        return false;
    }

    /* Delete unreferenced nodes */
    char **del_ids = NULL;
    size_t del_cnt = 0, del_cap = 0;
    if (sqlite3_prepare_v2(s->db, "SELECT id FROM nodes", -1, &stmt, NULL) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            const char *id = (const char *)sqlite3_column_text(stmt, 0);
            if (id && !strmap_contains(&keep_nodes, id)) {
                if (del_cnt == del_cap) {
                    del_cap = del_cap ? del_cap * 2 : 32;
                    del_ids = (char **)realloc(del_ids, del_cap * sizeof(char *));
                }
                del_ids[del_cnt++] = xstrdup(id);
            }
        }
        sqlite3_finalize(stmt);
    }
    if (del_cnt > 0) {
        sqlite3_stmt *del_stmt = NULL;
        if (sqlite3_prepare_v2(s->db, "DELETE FROM nodes WHERE id=?", -1, &del_stmt, NULL) == SQLITE_OK) {
            for (size_t i = 0; i < del_cnt; i++) {
                sqlite3_bind_text(del_stmt, 1, del_ids[i], -1, SQLITE_STATIC);
                sqlite3_step(del_stmt);
                sqlite3_reset(del_stmt);
                strmap_del(&s->nodes, del_ids[i], free);
                free(del_ids[i]);
            }
            sqlite3_finalize(del_stmt);
        }
    }
    free(del_ids);

    /* Delete unreferenced chunks */
    del_ids = NULL;
    del_cnt = 0;
    del_cap = 0;
    if (sqlite3_prepare_v2(s->db, "SELECT id FROM chunks", -1, &stmt, NULL) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            const char *id = (const char *)sqlite3_column_text(stmt, 0);
            if (id && !strmap_contains(&keep_chunks, id)) {
                if (del_cnt == del_cap) {
                    del_cap = del_cap ? del_cap * 2 : 32;
                    del_ids = (char **)realloc(del_ids, del_cap * sizeof(char *));
                }
                del_ids[del_cnt++] = xstrdup(id);
            }
        }
        sqlite3_finalize(stmt);
    }
    if (del_cnt > 0) {
        sqlite3_stmt *del_stmt = NULL;
        if (sqlite3_prepare_v2(s->db, "DELETE FROM chunks WHERE id=?", -1, &del_stmt, NULL) == SQLITE_OK) {
            for (size_t i = 0; i < del_cnt; i++) {
                sqlite3_bind_text(del_stmt, 1, del_ids[i], -1, SQLITE_STATIC);
                sqlite3_step(del_stmt);
                sqlite3_reset(del_stmt);
                strmap_del(&s->chunks, del_ids[i], free);
                free(del_ids[i]);
            }
            sqlite3_finalize(del_stmt);
        }
    }
    free(del_ids);

    strmap_free(&keep_nodes, NULL);
    strmap_free(&keep_chunks, NULL);
    return true;
}
