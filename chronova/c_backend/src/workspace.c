#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#endif
#include "workspace.h"
#include "base64.h"
#include "quadtree.h"
#include "rope.h"
#include "sqlite3.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#include <time.h>
#endif

typedef struct {
    const char *asset;
    const char *name;
    const char *title;
    const char *credit;
    const char *source;
} DemoPhoto;

static const DemoPhoto DEMO_PHOTOS[3] = {
    { "mountain-lake.jpg", "Demo - Mountain lake.jpg", "Mountain lake",
      "Luca Bravo / Unsplash", "https://unsplash.com/photos/IT6aov1ScW0" },
    { "forest.jpg", "Demo - Forest light.jpg", "Forest light",
      "Sebastian Unrau / Unsplash", "https://unsplash.com/photos/sp-p7uuT0tw" },
    { "coffee.jpg", "Demo - Coffee break.jpg", "Coffee break",
      "Nathan Dumlao / Unsplash", "https://unsplash.com/photos/Ic8RmXGyfNc" },
};

static const DemoPhoto *find_demo(const char *name) {
    if (!name) return NULL;
    for (int i = 0; i < 3; i++) {
        if (strcmp(DEMO_PHOTOS[i].name, name) == 0) return &DEMO_PHOTOS[i];
    }
    return NULL;
}

static void utc_now_iso(char out[64]) {
#ifdef _WIN32
    SYSTEMTIME st;
    GetSystemTime(&st);
    snprintf(out, 64, "%04u-%02u-%02uT%02u:%02u:%02u.%03u+00:00",
             (unsigned)st.wYear % 10000u, (unsigned)st.wMonth % 100u, (unsigned)st.wDay % 100u,
             (unsigned)st.wHour % 100u, (unsigned)st.wMinute % 100u, (unsigned)st.wSecond % 100u,
             (unsigned)st.wMilliseconds % 1000u);
#else
    struct timespec ts;
    if (timespec_get(&ts, TIME_UTC) != TIME_UTC) {
        ts.tv_sec = time(NULL);
        ts.tv_nsec = 0;
    }
    struct tm tm_utc;
    gmtime_r(&ts.tv_sec, &tm_utc);
    unsigned ms = (unsigned)(ts.tv_nsec / 1000000L) % 1000u;
    snprintf(out, 64, "%04u-%02u-%02uT%02u:%02u:%02u.%03u+00:00",
             (unsigned)(tm_utc.tm_year + 1900) % 10000u, (unsigned)(tm_utc.tm_mon + 1) % 100u,
             (unsigned)tm_utc.tm_mday % 100u, (unsigned)tm_utc.tm_hour % 100u,
             (unsigned)tm_utc.tm_min % 100u, (unsigned)tm_utc.tm_sec % 100u, ms);
#endif
}

static char *data_url_png(const ImageRGBA *img, Problem *prob) {
    uint8_t *png = NULL;
    size_t plen = 0;
    if (!img_encode_png(img, &png, &plen, prob)) return NULL;
    size_t blen = 0;
    char *b64 = base64_encode(png, plen, &blen);
    free(png);
    if (!b64) { problem_set(prob, 500, "Out of memory"); return NULL; }
    const char *prefix = "data:image/png;base64,";
    size_t pref_len = strlen(prefix);
    char *res = (char *)malloc(pref_len + blen + 1);
    if (!res) { free(b64); problem_set(prob, 500, "Out of memory"); return NULL; }
    memcpy(res, prefix, pref_len);
    memcpy(res + pref_len, b64, blen + 1);
    free(b64);
    return res;
}

static JsonVal *row_to_json(sqlite3_stmt *stmt) {
    JsonVal *obj = json_obj();
    int cols = sqlite3_column_count(stmt);
    for (int i = 0; i < cols; i++) {
        const char *name = sqlite3_column_name(stmt, i);
        int t = sqlite3_column_type(stmt, i);
        if (t == SQLITE_NULL) {
            json_obj_set(obj, name, json_null());
        } else if (t == SQLITE_INTEGER) {
            json_obj_set(obj, name, json_int(sqlite3_column_int64(stmt, i)));
        } else if (t == SQLITE_FLOAT) {
            json_obj_set(obj, name, json_double(sqlite3_column_double(stmt, i)));
        } else {
            const char *txt = (const char *)sqlite3_column_text(stmt, i);
            int bytes = sqlite3_column_bytes(stmt, i);
            json_obj_set(obj, name, json_str_len(txt ? txt : "", (size_t)bytes));
        }
    }
    return obj;
}

static JsonVal *fetch_single_row(sqlite3 *db, const char *sql, int64_t arg1, bool two_args, int64_t arg2, Problem *prob) {
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        problem_set(prob, 500, sqlite3_errmsg(db));
        return NULL;
    }
    sqlite3_bind_int64(stmt, 1, arg1);
    if (two_args) sqlite3_bind_int64(stmt, 2, arg2);
    int rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        problem_set(prob, 404, "That file, branch or version does not exist.");
        return NULL;
    }
    JsonVal *row = row_to_json(stmt);
    sqlite3_finalize(stmt);
    return row;
}

static JsonVal *fetch_rows(sqlite3 *db, const char *sql, bool has_arg, int64_t arg1, Problem *prob) {
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        problem_set(prob, 500, sqlite3_errmsg(db));
        return NULL;
    }
    if (has_arg) sqlite3_bind_int64(stmt, 1, arg1);
    JsonVal *arr = json_arr();
    while (1) {
        int rc = sqlite3_step(stmt);
        if (rc == SQLITE_ROW) {
            json_arr_push(arr, row_to_json(stmt));
        } else if (rc == SQLITE_DONE) {
            break;
        } else {
            json_free(arr);
            arr = NULL;
            problem_set(prob, 500, sqlite3_errmsg(db));
            break;
        }
    }
    sqlite3_finalize(stmt);
    return arr;
}

static bool exec_sql(sqlite3 *db, const char *sql, Problem *prob) {
    char *err = NULL;
    int rc = sqlite3_exec(db, sql, NULL, NULL, &err);
    if (rc != SQLITE_OK) {
        problem_set(prob, 500, err ? err : sqlite3_errmsg(db));
        sqlite3_free(err);
        return false;
    }
    return true;
}

void ws_init(Workspace *ws, Store *store) {
    ws->store = store;
}

JsonVal *ws_file(Workspace *ws, int64_t file_id, Problem *prob) {
    return fetch_single_row(ws->store->db, "SELECT * FROM files WHERE id=?", file_id, false, 0, prob);
}

JsonVal *ws_version(Workspace *ws, int64_t version_id, Problem *prob) {
    return fetch_single_row(ws->store->db, "SELECT * FROM versions WHERE id=?", version_id, false, 0, prob);
}

static JsonVal *ws_branch(Workspace *ws, int64_t file_id, int64_t branch_id, Problem *prob) {
    return fetch_single_row(ws->store->db, "SELECT * FROM branches WHERE file_id=? AND id=?",
                            file_id, true, branch_id, prob);
}

JsonVal *ws_files(Workspace *ws, Problem *prob) {
    const char *sql =
        "SELECT f.*, COUNT(v.id) AS version_count, "
        "(SELECT head FROM branches WHERE file_id=f.id AND name='main') AS head "
        "FROM files f "
        "LEFT JOIN versions v ON v.file_id=f.id GROUP BY f.id ORDER BY f.id";
    JsonVal *rows = fetch_rows(ws->store->db, sql, false, 0, prob);
    if (!rows) return NULL;

    for (size_t i = 0; i < rows->u.arr.count; i++) {
        JsonVal *row = rows->u.arr.items[i];
        const char *name = json_obj_get_str(row, "name", NULL);
        const DemoPhoto *demo = find_demo(name);
        if (demo) {
            JsonVal *d = json_obj();
            json_obj_set(d, "asset", json_str(demo->asset));
            json_obj_set(d, "name", json_str(demo->name));
            json_obj_set(d, "title", json_str(demo->title));
            json_obj_set(d, "credit", json_str(demo->credit));
            json_obj_set(d, "source", json_str(demo->source));
            json_obj_set(row, "demo", d);
        } else {
            json_obj_set(row, "demo", json_null());
        }
        json_obj_set(row, "legacy_example", json_bool(name && strcmp(name, "Courtyard study.png") == 0));
    }
    return rows;
}

JsonVal *ws_details(Workspace *ws, int64_t file_id, Problem *prob) {
    JsonVal *result = ws_file(ws, file_id, prob);
    if (!result) return NULL;
    JsonVal *branches = fetch_rows(ws->store->db, "SELECT * FROM branches WHERE file_id=? ORDER BY id", true, file_id, prob);
    if (!branches) { json_free(result); return NULL; }
    JsonVal *versions = fetch_rows(ws->store->db, "SELECT * FROM versions WHERE file_id=? ORDER BY id", true, file_id, prob);
    if (!versions) { json_free(branches); json_free(result); return NULL; }
    json_obj_set(result, "branches", branches);
    json_obj_set(result, "versions", versions);
    return result;
}

static int64_t record_version(Workspace *ws, int64_t file_id, int64_t branch_id, bool has_parent, int64_t parent_id,
                              const char *root, int64_t raw_size, const char *message, Problem *prob) {
    sqlite3 *db = ws->store->db;
    sqlite3_stmt *stmt = NULL;
    const char *sql = "INSERT INTO versions (file_id,branch_id,parent_id,root,raw_size,message,created_at) VALUES(?,?,?,?,?,?,?)";
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        problem_set(prob, 500, sqlite3_errmsg(db));
        return -1;
    }
    char ts[64];
    utc_now_iso(ts);
    sqlite3_bind_int64(stmt, 1, file_id);
    sqlite3_bind_int64(stmt, 2, branch_id);
    if (has_parent) sqlite3_bind_int64(stmt, 3, parent_id);
    else sqlite3_bind_null(stmt, 3);
    if (root && root[0]) sqlite3_bind_text(stmt, 4, root, -1, SQLITE_STATIC);
    else sqlite3_bind_null(stmt, 4);
    sqlite3_bind_int64(stmt, 5, raw_size);
    sqlite3_bind_text(stmt, 6, message, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 7, ts, -1, SQLITE_STATIC);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        problem_set(prob, 500, sqlite3_errmsg(db));
        return -1;
    }
    int64_t version_id = sqlite3_last_insert_rowid(db);

    if (sqlite3_prepare_v2(db, "UPDATE branches SET head=? WHERE id=?", -1, &stmt, NULL) != SQLITE_OK) {
        problem_set(prob, 500, sqlite3_errmsg(db));
        return -1;
    }
    sqlite3_bind_int64(stmt, 1, version_id);
    sqlite3_bind_int64(stmt, 2, branch_id);
    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        problem_set(prob, 500, sqlite3_errmsg(db));
        return -1;
    }
    return version_id;
}

static JsonVal *ws_create_impl(Workspace *ws, const char *name, const char *kind,
                               const char *text, size_t text_len, const ImageRGBA *img,
                               int64_t original_size, Problem *prob) {
    sqlite3 *db = ws->store->db;
    if (!exec_sql(db, "BEGIN IMMEDIATE", prob)) return NULL;

    char ts[64];
    utc_now_iso(ts);

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db, "INSERT INTO files(name,kind,original_size,created_at) VALUES(?,?,?,?)", -1, &stmt, NULL) != SQLITE_OK) {
        problem_set(prob, 500, sqlite3_errmsg(db));
        exec_sql(db, "ROLLBACK", NULL);
        return NULL;
    }
    sqlite3_bind_text(stmt, 1, name, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 2, kind, -1, SQLITE_STATIC);
    sqlite3_bind_int64(stmt, 3, original_size);
    sqlite3_bind_text(stmt, 4, ts, -1, SQLITE_STATIC);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        problem_set(prob, 500, sqlite3_errmsg(db));
        exec_sql(db, "ROLLBACK", NULL);
        return NULL;
    }
    int64_t file_id = sqlite3_last_insert_rowid(db);

    if (sqlite3_prepare_v2(db, "INSERT INTO branches(file_id,name) VALUES(?,?)", -1, &stmt, NULL) != SQLITE_OK) {
        problem_set(prob, 500, sqlite3_errmsg(db));
        exec_sql(db, "ROLLBACK", NULL);
        return NULL;
    }
    sqlite3_bind_int64(stmt, 1, file_id);
    sqlite3_bind_text(stmt, 2, "main", -1, SQLITE_STATIC);
    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        problem_set(prob, 500, sqlite3_errmsg(db));
        exec_sql(db, "ROLLBACK", NULL);
        return NULL;
    }
    int64_t branch_id = sqlite3_last_insert_rowid(db);

    char root[65] = {0};
    int64_t raw_size = 0;
    if (strcmp(kind, "text") == 0) {
        if (!rope_build(ws->store, text, text_len, root, prob)) {
            exec_sql(db, "ROLLBACK", NULL);
            return NULL;
        }
        raw_size = (int64_t)text_len;
    } else {
        if (!quad_build(ws->store, img, NULL, root, prob)) {
            exec_sql(db, "ROLLBACK", NULL);
            return NULL;
        }
        raw_size = (int64_t)img->width * (int64_t)img->height * 4LL;
    }

    int64_t version_id = record_version(ws, file_id, branch_id, false, 0, root, raw_size, "Original upload", prob);
    if (version_id < 0 || !store_prune_unreferenced(ws->store, prob) || !exec_sql(db, "COMMIT", prob)) {
        exec_sql(db, "ROLLBACK", NULL);
        return NULL;
    }

    JsonVal *res = json_obj();
    json_obj_set(res, "file_id", json_int(file_id));
    json_obj_set(res, "branch_id", json_int(branch_id));
    json_obj_set(res, "version_id", json_int(version_id));
    return res;
}

JsonVal *ws_create_text(Workspace *ws, const char *name, const char *text, size_t byte_len,
                        int64_t original_size, Problem *prob) {
    return ws_create_impl(ws, name, "text", text, byte_len, NULL, original_size, prob);
}

JsonVal *ws_create_image(Workspace *ws, const char *name, const ImageRGBA *img,
                         int64_t original_size, Problem *prob) {
    return ws_create_impl(ws, name, "image", NULL, 0, img, original_size, prob);
}

JsonVal *ws_create_city(Workspace *ws, const char *name, const ImageRGBA *img,
                        int64_t original_size, Problem *prob) {
    return ws_create_impl(ws, name, "city", NULL, 0, img, original_size, prob);
}

static JsonVal *ws_save_impl(Workspace *ws, int64_t file_id, int64_t branch_id, int64_t base,
                             const char *expected_kind, const char *text, size_t text_len,
                             const ImageRGBA *img, const char *message, Problem *prob) {
    sqlite3 *db = ws->store->db;
    if (!exec_sql(db, "BEGIN IMMEDIATE", prob)) return NULL;

    JsonVal *branch = ws_branch(ws, file_id, branch_id, prob);
    if (!branch) { exec_sql(db, "ROLLBACK", NULL); return NULL; }
    int64_t head = 0;
    if (!json_obj_get_int(branch, "head", &head) || head != base) {
        json_free(branch);
        exec_sql(db, "ROLLBACK", NULL);
        problem_set(prob, 409, "This is not the branch head. Create a branch here, or return to the latest version.");
        return NULL;
    }
    json_free(branch);

    JsonVal *prev = ws_version(ws, base, prob);
    if (!prev) { exec_sql(db, "ROLLBACK", NULL); return NULL; }
    const char *prev_root = json_obj_get_str(prev, "root", NULL);

    JsonVal *file = ws_file(ws, file_id, prob);
    if (!file) { json_free(prev); exec_sql(db, "ROLLBACK", NULL); return NULL; }
    const char *kind = json_obj_get_str(file, "kind", NULL);
    bool kind_ok = kind && (strcmp(kind, expected_kind) == 0 ||
                            (strcmp(expected_kind, "image") == 0 && strcmp(kind, "city") == 0));
    if (!kind_ok) {
        json_free(file);
        json_free(prev);
        exec_sql(db, "ROLLBACK", NULL);
        problem_set(prob, 400, "File kind mismatch.");
        return NULL;
    }

    char root[65] = {0};
    int64_t size = 0;
    bool ok = false;
    if (strcmp(kind, "text") == 0) {
        ok = rope_update(ws->store, prev_root, text, text_len, root, prob);
        size = (int64_t)text_len;
    } else {
        ok = quad_build(ws->store, img, prev_root, root, prob);
        size = (int64_t)img->width * (int64_t)img->height * 4LL;
    }
    json_free(file);
    json_free(prev);
    if (!ok) {
        exec_sql(db, "ROLLBACK", NULL);
        return NULL;
    }

    int64_t version_id = record_version(ws, file_id, branch_id, true, base, root, size, message, prob);
    if (version_id < 0 || !store_prune_unreferenced(ws->store, prob) || !exec_sql(db, "COMMIT", prob)) {
        exec_sql(db, "ROLLBACK", NULL);
        return NULL;
    }

    JsonVal *res = json_obj();
    json_obj_set(res, "version_id", json_int(version_id));
    return res;
}

JsonVal *ws_save_text(Workspace *ws, int64_t file_id, int64_t branch_id, int64_t base,
                      const char *text, size_t byte_len, const char *message, Problem *prob) {
    return ws_save_impl(ws, file_id, branch_id, base, "text", text, byte_len, NULL, message, prob);
}

JsonVal *ws_save_image(Workspace *ws, int64_t file_id, int64_t branch_id, int64_t base,
                       const ImageRGBA *img, const char *message, Problem *prob) {
    return ws_save_impl(ws, file_id, branch_id, base, "image", NULL, 0, img, message, prob);
}

JsonVal *ws_create_branch(Workspace *ws, int64_t file_id, int64_t version_id,
                          const char *name, Problem *prob) {
    JsonVal *version = ws_version(ws, version_id, prob);
    if (!version) return NULL;
    int64_t v_fid = 0;
    json_obj_get_int(version, "file_id", &v_fid);
    json_free(version);
    if (v_fid != file_id) {
        problem_set(prob, 400, "Choose a version of this file.");
        return NULL;
    }

    /* Trim leading/trailing ASCII whitespace */
    while (*name == ' ' || *name == '\t' || *name == '\r' || *name == '\n') name++;
    size_t len = strlen(name);
    while (len > 0 && (name[len - 1] == ' ' || name[len - 1] == '\t' || name[len - 1] == '\r' || name[len - 1] == '\n')) len--;
    size_t cp_len = utf8_strlen(name, len);
    if (cp_len == 0 || cp_len > 48) {
        problem_set(prob, 400, "Branch names must contain 1-48 characters.");
        return NULL;
    }
    char *trimmed = xstrndup(name, len);
    if (!trimmed) { problem_set(prob, 500, "Out of memory"); return NULL; }

    sqlite3 *db = ws->store->db;
    if (!exec_sql(db, "BEGIN IMMEDIATE", prob)) { free(trimmed); return NULL; }

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db, "INSERT INTO branches(file_id,name,head) VALUES(?,?,?)", -1, &stmt, NULL) != SQLITE_OK) {
        problem_set(prob, 500, sqlite3_errmsg(db));
        exec_sql(db, "ROLLBACK", NULL);
        free(trimmed);
        return NULL;
    }
    sqlite3_bind_int64(stmt, 1, file_id);
    sqlite3_bind_text(stmt, 2, trimmed, -1, SQLITE_STATIC);
    sqlite3_bind_int64(stmt, 3, version_id);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    free(trimmed);

    if (rc == SQLITE_CONSTRAINT) {
        exec_sql(db, "ROLLBACK", NULL);
        problem_set(prob, 409, "A branch with that name already exists.");
        return NULL;
    }
    if (rc != SQLITE_DONE) {
        exec_sql(db, "ROLLBACK", NULL);
        problem_set(prob, 500, sqlite3_errmsg(db));
        return NULL;
    }
    int64_t branch_id = sqlite3_last_insert_rowid(db);
    if (!exec_sql(db, "COMMIT", prob)) {
        exec_sql(db, "ROLLBACK", NULL);
        return NULL;
    }
    JsonVal *res = json_obj();
    json_obj_set(res, "branch_id", json_int(branch_id));
    return res;
}

JsonVal *ws_restore(Workspace *ws, int64_t file_id, int64_t branch_id, int64_t version_id,
                    int64_t expected_head, const char *description, Problem *prob) {
    sqlite3 *db = ws->store->db;
    if (!exec_sql(db, "BEGIN IMMEDIATE", prob)) return NULL;

    JsonVal *branch = ws_branch(ws, file_id, branch_id, prob);
    if (!branch) { exec_sql(db, "ROLLBACK", NULL); return NULL; }
    JsonVal *target = ws_version(ws, version_id, prob);
    if (!target) { json_free(branch); exec_sql(db, "ROLLBACK", NULL); return NULL; }

    int64_t t_fid = 0, b_head = 0, t_size = 0;
    json_obj_get_int(target, "file_id", &t_fid);
    json_obj_get_int(branch, "head", &b_head);
    json_obj_get_int(target, "raw_size", &t_size);
    const char *t_root = json_obj_get_str(target, "root", NULL);

    if (t_fid != file_id) {
        json_free(branch); json_free(target);
        exec_sql(db, "ROLLBACK", NULL);
        problem_set(prob, 400, "Choose a version of this file.");
        return NULL;
    }
    if (b_head != expected_head) {
        json_free(branch); json_free(target);
        exec_sql(db, "ROLLBACK", NULL);
        problem_set(prob, 409, "The branch changed. Reload before restoring.");
        return NULL;
    }

    char fallback[64];
    snprintf(fallback, sizeof(fallback), "Restored version %lld", (long long)version_id);
    int64_t restored = record_version(ws, file_id, branch_id, true, b_head, t_root, t_size,
                                      description ? description : fallback, prob);
    json_free(branch);
    json_free(target);

    if (restored < 0 || !exec_sql(db, "COMMIT", prob)) {
        exec_sql(db, "ROLLBACK", NULL);
        return NULL;
    }
    JsonVal *res = json_obj();
    json_obj_set(res, "version_id", json_int(restored));
    return res;
}

bool ws_content(Workspace *ws, int64_t version_id, char **out_kind, char **out_name,
                char **out_text, size_t *out_text_len, ImageRGBA *out_img, Problem *prob) {
    if (out_kind) *out_kind = NULL;
    if (out_name) *out_name = NULL;
    if (out_text) *out_text = NULL;
    if (out_text_len) *out_text_len = 0;
    if (out_img) memset(out_img, 0, sizeof(*out_img));

    JsonVal *version = ws_version(ws, version_id, prob);
    if (!version) return false;
    int64_t file_id = 0;
    json_obj_get_int(version, "file_id", &file_id);
    const char *root = json_obj_get_str(version, "root", NULL);

    JsonVal *file = ws_file(ws, file_id, prob);
    if (!file) { json_free(version); return false; }
    const char *kind = json_obj_get_str(file, "kind", NULL);
    const char *name = json_obj_get_str(file, "name", NULL);

    bool ok = false;
    if (kind && strcmp(kind, "text") == 0) {
        char *txt = NULL;
        size_t tlen = 0;
        ok = rope_reconstruct(ws->store, root, &txt, &tlen, prob);
        if (ok && out_text) {
            *out_text = txt;
            if (out_text_len) *out_text_len = tlen;
        } else {
            free(txt);
        }
    } else if (kind && (strcmp(kind, "image") == 0 || strcmp(kind, "city") == 0)) {
        if (out_img) ok = quad_reconstruct(ws->store, root, out_img, prob);
        else ok = true;
    }
    if (ok) {
        if (out_kind && kind) *out_kind = xstrdup(kind);
        if (out_name && name) *out_name = xstrdup(name);
    }
    json_free(file);
    json_free(version);
    return ok;
}

JsonVal *ws_version_details(Workspace *ws, int64_t version_id, Problem *prob) {
    JsonVal *version = ws_version(ws, version_id, prob);
    if (!version) return NULL;
    int64_t file_id = 0;
    json_obj_get_int(version, "file_id", &file_id);
    const char *root = json_obj_get_str(version, "root", NULL);

    JsonVal *file = ws_file(ws, file_id, prob);
    if (!file) { json_free(version); return NULL; }
    const char *kind = json_obj_get_str(file, "kind", NULL);
    json_obj_set(version, "kind", json_str(kind));

    if (kind && strcmp(kind, "text") == 0) {
        char *txt = NULL;
        size_t tlen = 0;
        if (!rope_reconstruct(ws->store, root, &txt, &tlen, prob)) {
            json_free(file);
            json_free(version);
            return NULL;
        }
        json_obj_set(version, "text", json_str_len(txt, tlen));
        free(txt);
    } else {
        JsonVal *node = store_node(ws->store, root, prob);
        if (!node) {
            json_free(file);
            json_free(version);
            return NULL;
        }
        int64_t w = 0, h = 0;
        json_obj_get_int(node, "width", &w);
        json_obj_get_int(node, "height", &h);
        json_free(node);
        json_obj_set(version, "width", json_int(w));
        json_obj_set(version, "height", json_int(h));
    }
    json_free(file);
    return version;
}

typedef struct {
    Workspace *ws;
    StrMap *before;
    JsonVal *entries;
    int max_depth;
    bool truncated;
    Problem *prob;
} TreeVisitor;

static bool tree_visit(TreeVisitor *tv, const char *key, const char *path, const char *parent,
                       int level, int64_t start, int64_t x, int64_t y) {
    if (tv->entries->u.arr.count >= 2500) {
        tv->truncated = true;
        return true;
    }
    JsonVal *node = store_node(tv->ws->store, key, tv->prob);
    if (!node) return false;

    const char *type = json_obj_get_str(node, "type", NULL);
    const char *chunk = json_obj_get_str(node, "chunk", NULL);
    JsonVal *children = json_obj_get(node, "children");
    bool is_leaf = (chunk != NULL);
    bool has_children = (children != NULL && children->type == JSON_ARRAY);

    JsonVal *item = json_obj();
    json_obj_set(item, "id", json_str(key));
    json_obj_set(item, "path", json_str(path));
    json_obj_set(item, "parent", parent ? json_str(parent) : json_null());
    json_obj_set(item, "depth", json_int(level));
    json_obj_set(item, "type", json_str(type ? type : ""));
    json_obj_set(item, "shared", json_bool(strmap_contains(tv->before, key)));
    json_obj_set(item, "leaf", json_bool(is_leaf));
    json_obj_set(item, "children", has_children ? json_clone(children) : json_arr());
    json_obj_set(item, "collapsed", json_bool(level >= tv->max_depth && has_children));

    bool is_rope = (type && strncmp(type, "rope", 4) == 0);
    int64_t len = 0, w = 0, h = 0;
    if (is_rope) {
        json_obj_get_int(node, "length", &len);
        json_obj_set(item, "start", json_int(start));
        json_obj_set(item, "end", json_int(start + len));
        json_obj_set(item, "length", json_int(len));
    } else {
        json_obj_get_int(node, "width", &w);
        json_obj_get_int(node, "height", &h);
        json_obj_set(item, "x", json_int(x));
        json_obj_set(item, "y", json_int(y));
        json_obj_set(item, "width", json_int(w));
        json_obj_set(item, "height", json_int(h));
    }
    json_arr_push(tv->entries, item);

    bool ok = true;
    if (!is_leaf && level < tv->max_depth && has_children) {
        int64_t offset = start;
        QuadRegion regs[4];
        if (!is_rope) quad_regions((int)w, (int)h, regs);
        for (size_t i = 0; i < children->u.arr.count; i++) {
            const char *child_key = children->u.arr.items[i]->u.str.ptr;
            char cpath[128];
            snprintf(cpath, sizeof(cpath), "%s.%zu", path, i);
            if (is_rope) {
                if (!tree_visit(tv, child_key, cpath, path, level + 1, offset, 0, 0)) {
                    ok = false;
                    break;
                }
                size_t clen = 0;
                if (!rope_length(tv->ws->store, child_key, &clen, tv->prob)) {
                    ok = false;
                    break;
                }
                offset += (int64_t)clen;
            } else {
                if (!tree_visit(tv, child_key, cpath, path, level + 1, 0,
                                x + regs[i].x, y + regs[i].y)) {
                    ok = false;
                    break;
                }
            }
        }
    }
    json_free(node);
    return ok;
}

JsonVal *ws_tree(Workspace *ws, int64_t version_id, int64_t against_id, int depth, Problem *prob) {
    JsonVal *version = ws_version(ws, version_id, prob);
    if (!version) return NULL;
    int64_t v_fid = 0;
    json_obj_get_int(version, "file_id", &v_fid);
    JsonVal *parent_val = json_obj_get(version, "parent_id");
    int64_t ref_id = 0;
    if (against_id > 0) ref_id = against_id;
    else if (parent_val && parent_val->type == JSON_INT) ref_id = parent_val->u.integer;

    JsonVal *reference = NULL;
    if (ref_id > 0) {
        reference = ws_version(ws, ref_id, prob);
        if (!reference) { json_free(version); return NULL; }
        int64_t r_fid = 0;
        json_obj_get_int(reference, "file_id", &r_fid);
        if (r_fid != v_fid) {
            json_free(reference);
            json_free(version);
            problem_set(prob, 400, "Compare roots belonging to the same file.");
            return NULL;
        }
    }

    StrMap before, current, chunks;
    strmap_init(&before, 128);
    strmap_init(&current, 128);
    strmap_init(&chunks, 128);

    if (reference) {
        const char *rroot = json_obj_get_str(reference, "root", NULL);
        StrMap dummy;
        strmap_init(&dummy, 64);
        bool ok = store_reachable(ws->store, rroot, &before, &dummy, prob);
        strmap_free(&dummy, NULL);
        if (!ok) {
            strmap_free(&before, NULL); strmap_free(&current, NULL); strmap_free(&chunks, NULL);
            json_free(reference); json_free(version);
            return NULL;
        }
    }

    const char *vroot = json_obj_get_str(version, "root", NULL);
    if (!store_reachable(ws->store, vroot, &current, &chunks, prob)) {
        strmap_free(&before, NULL); strmap_free(&current, NULL); strmap_free(&chunks, NULL);
        json_free(reference); json_free(version);
        return NULL;
    }

    TreeVisitor tv = { ws, &before, json_arr(), depth, false, prob };
    if (vroot && vroot[0]) {
        if (!tree_visit(&tv, vroot, "r", NULL, 0, 0, 0, 0)) {
            json_free(tv.entries);
            strmap_free(&before, NULL); strmap_free(&current, NULL); strmap_free(&chunks, NULL);
            json_free(reference); json_free(version);
            return NULL;
        }
    }

    size_t reused_cnt = 0;
    for (size_t i = 0; i < current.bucket_count; i++) {
        for (MapEntry *e = current.buckets[i]; e; e = e->next) {
            if (strmap_contains(&before, e->key)) reused_cnt++;
        }
    }

    JsonVal *res = json_obj();
    json_obj_set(res, "nodes", tv.entries);
    json_obj_set(res, "total", json_int((int64_t)current.count));
    json_obj_set(res, "chunks", json_int((int64_t)chunks.count));
    json_obj_set(res, "new", json_int((int64_t)(current.count - reused_cnt)));
    json_obj_set(res, "reused", json_int((int64_t)reused_cnt));
    json_obj_set(res, "against", reference ? json_int(ref_id) : json_null());
    json_obj_set(res, "truncated", json_bool(tv.truncated));

    strmap_free(&before, NULL);
    strmap_free(&current, NULL);
    strmap_free(&chunks, NULL);
    json_free(reference);
    json_free(version);
    return res;
}

JsonVal *ws_inspect(Workspace *ws, const char *key, Problem *prob) {
    JsonVal *node = store_node(ws->store, key, prob);
    if (!node) return NULL;
    json_obj_set(node, "id", json_str(key));

    const char *chunk = json_obj_get_str(node, "chunk", NULL);
    if (chunk) {
        const uint8_t *payload = NULL;
        size_t plen = 0;
        if (!store_chunk(ws->store, chunk, &payload, &plen, prob)) {
            json_free(node);
            return NULL;
        }
        json_obj_set(node, "payload_bytes", json_int((int64_t)plen));
        const char *type = json_obj_get_str(node, "type", NULL);
        if (type && strncmp(type, "rope", 4) == 0) {
            json_obj_set(node, "text", json_str_len((const char *)payload, plen));
        } else {
            JsonVal *bytes = json_arr();
            size_t lim = plen < 32 ? plen : 32;
            for (size_t i = 0; i < lim; i++) {
                json_arr_push(bytes, json_int(payload[i]));
            }
            json_obj_set(node, "first_rgba_bytes", bytes);
        }
    }
    return node;
}

static size_t canonical_json_bytes(const JsonVal *v) {
    size_t len = 0;
    char *s = json_stringify(v, true, &len);
    free(s);
    return len;
}

static int64_t file_size_bytes(const char *path) {
    if (!path || strcmp(path, ":memory:") == 0) return 0;
#ifdef _WIN32
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &data)) return 0;
    LARGE_INTEGER li;
    li.HighPart = data.nFileSizeHigh;
    li.LowPart = data.nFileSizeLow;
    return (int64_t)li.QuadPart;
#else
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return (int64_t)st.st_size;
#endif
}

JsonVal *ws_analytics(Workspace *ws, int64_t file_id, const char *db_path, Problem *prob) {
    JsonVal *details = ws_details(ws, file_id, prob);
    if (!details) return NULL;
    JsonVal *versions = json_obj_get(details, "versions");
    JsonVal *branches = json_obj_get(details, "branches");

    /* fixed_meta: canonical JSON of file row + each branch row */
    JsonVal *file_only = json_obj();
    for (size_t i = 0; i < details->u.obj.count; i++) {
        const char *k = details->u.obj.entries[i].key;
        if (strcmp(k, "versions") != 0 && strcmp(k, "branches") != 0) {
            json_obj_set(file_only, k, json_clone(details->u.obj.entries[i].val));
        }
    }
    int64_t fixed_meta = (int64_t)canonical_json_bytes(file_only);
    json_free(file_only);
    for (size_t i = 0; i < branches->u.arr.count; i++) {
        fixed_meta += (int64_t)canonical_json_bytes(branches->u.arr.items[i]);
    }

    StrMap all_nodes, all_chunks, occ;
    strmap_init(&all_nodes, 256);
    strmap_init(&all_chunks, 256);
    strmap_init(&occ, 256);

    int64_t baseline_payload = 0, version_meta = 0;
    int64_t payload_bytes = 0, chunk_ids = 0, node_bytes = 0;
    JsonVal *series = json_arr();

    int64_t last_actual = 0, last_full = 0;
    for (size_t i = 0; i < versions->u.arr.count; i++) {
        JsonVal *v = versions->u.arr.items[i];
        int64_t vid = 0, raw_size = 0;
        json_obj_get_int(v, "id", &vid);
        json_obj_get_int(v, "raw_size", &raw_size);
        const char *vroot = json_obj_get_str(v, "root", NULL);

        StrMap v_nodes, v_chunks;
        strmap_init(&v_nodes, 128);
        strmap_init(&v_chunks, 128);
        if (!store_reachable(ws->store, vroot, &v_nodes, &v_chunks, prob)) {
            strmap_free(&v_nodes, NULL); strmap_free(&v_chunks, NULL);
            strmap_free(&all_nodes, NULL); strmap_free(&all_chunks, NULL); strmap_free(&occ, NULL);
            json_free(series); json_free(details);
            return NULL;
        }

        for (size_t b = 0; b < v_chunks.bucket_count; b++) {
            for (MapEntry *e = v_chunks.buckets[b]; e; e = e->next) {
                MapEntry *oe = strmap_get(&occ, e->key);
                if (oe) oe->len++;
                else strmap_put(&occ, e->key, NULL, 1, NULL);

                if (!strmap_contains(&all_chunks, e->key)) {
                    const uint8_t *pdata = NULL;
                    size_t plen = 0;
                    if (!store_chunk(ws->store, e->key, &pdata, &plen, prob)) {
                        strmap_free(&v_nodes, NULL); strmap_free(&v_chunks, NULL);
                        strmap_free(&all_nodes, NULL); strmap_free(&all_chunks, NULL); strmap_free(&occ, NULL);
                        json_free(series); json_free(details);
                        return NULL;
                    }
                    payload_bytes += (int64_t)plen;
                    chunk_ids += (int64_t)strlen(e->key);
                    strmap_put(&all_chunks, e->key, NULL, 0, NULL);
                }
            }
        }

        for (size_t b = 0; b < v_nodes.bucket_count; b++) {
            for (MapEntry *e = v_nodes.buckets[b]; e; e = e->next) {
                if (!strmap_contains(&all_nodes, e->key)) {
                    const char *raw_node = NULL;
                    size_t nlen = 0;
                    if (!store_node_raw(ws->store, e->key, &raw_node, &nlen, prob)) {
                        strmap_free(&v_nodes, NULL); strmap_free(&v_chunks, NULL);
                        strmap_free(&all_nodes, NULL); strmap_free(&all_chunks, NULL); strmap_free(&occ, NULL);
                        json_free(series); json_free(details);
                        return NULL;
                    }
                    node_bytes += (int64_t)strlen(e->key) + (int64_t)nlen;
                    strmap_put(&all_nodes, e->key, NULL, 0, NULL);
                }
            }
        }

        strmap_free(&v_nodes, NULL);
        strmap_free(&v_chunks, NULL);

        baseline_payload += raw_size;
        version_meta += (int64_t)canonical_json_bytes(v);
        int64_t metadata = fixed_meta + version_meta;
        last_actual = payload_bytes + chunk_ids + node_bytes + metadata;
        last_full = baseline_payload + metadata;

        JsonVal *pt = json_obj();
        json_obj_set(pt, "version", json_int(vid));
        json_obj_set(pt, "persistent", json_int(last_actual));
        json_obj_set(pt, "full_copy", json_int(last_full));
        json_arr_push(series, pt);
    }

    int64_t shared_chunks = 0;
    for (size_t b = 0; b < occ.bucket_count; b++) {
        for (MapEntry *e = occ.buckets[b]; e; e = e->next) {
            if (e->len > 1) shared_chunks++;
        }
    }

    int64_t orig_size = 0;
    json_obj_get_int(details, "original_size", &orig_size);
    double saved_pct = last_full > 0 ? 100.0 * (1.0 - (double)last_actual / (double)last_full) : 0.0;

    JsonVal *res = json_obj();
    json_obj_set(res, "original_size", json_int(orig_size));
    json_obj_set(res, "versions", json_int((int64_t)versions->u.arr.count));
    json_obj_set(res, "unique_chunks", json_int((int64_t)all_chunks.count));
    json_obj_set(res, "shared_chunks", json_int(shared_chunks));
    json_obj_set(res, "nodes", json_int((int64_t)all_nodes.count));
    json_obj_set(res, "chunk_bytes", json_int(payload_bytes));
    json_obj_set(res, "overhead", json_int(chunk_ids + node_bytes + fixed_meta + version_meta));
    json_obj_set(res, "metadata_bytes", json_int(fixed_meta + version_meta));
    json_obj_set(res, "node_bytes", json_int(node_bytes));
    json_obj_set(res, "chunk_id_bytes", json_int(chunk_ids));
    json_obj_set(res, "actual", json_int(last_actual));
    json_obj_set(res, "full_copy", json_int(last_full));
    json_obj_set(res, "saved_percent", json_double(saved_pct));
    json_obj_set(res, "series", series);
    json_obj_set(res, "measurement", json_str(
        "Logical bytes: unique payloads + 64-byte SHA-256 IDs + canonical UTF-8 node and metadata JSON. "
        "Full copies use UTF-8 text or RGBA pixels plus the same metadata. Branch metadata uses its current state "
        "for all chart points. SQLite pages and indexes are reported separately; previews are not stored."));

    if (db_path) {
        size_t p_len = strlen(db_path);
        char *wal = (char *)malloc(p_len + 5);
        int64_t db_bytes = file_size_bytes(db_path);
        if (wal) {
            snprintf(wal, p_len + 5, "%s-wal", db_path);
            db_bytes += file_size_bytes(wal);
            free(wal);
        }
        json_obj_set(res, "workspace_database_bytes", json_int(db_bytes));
    }

    strmap_free(&all_nodes, NULL);
    strmap_free(&all_chunks, NULL);
    strmap_free(&occ, NULL);
    json_free(details);
    return res;
}

/* ---- Text line diff (LCS / Patience-style matching) ---- */

typedef struct {
    const char *ptr;
    size_t len;
    uint64_t hash;
} LineView;

static LineView *split_lines(const char *s, size_t len, size_t *out_count) {
    size_t cap = 32, count = 0;
    LineView *lines = (LineView *)malloc(cap * sizeof(LineView));
    if (!lines) { *out_count = 0; return NULL; }

    size_t i = 0;
    while (i < len) {
        size_t start = i;
        while (i < len && s[i] != '\n' && s[i] != '\r') i++;
        size_t end = i;
        if (i < len) {
            if (s[i] == '\r' && i + 1 < len && s[i + 1] == '\n') i += 2;
            else i++;
        }
        if (count == cap) {
            cap *= 2;
            LineView *nl = (LineView *)realloc(lines, cap * sizeof(LineView));
            if (!nl) { free(lines); *out_count = 0; return NULL; }
            lines = nl;
        }
        uint64_t h = 14695981039346656037ULL;
        for (size_t k = start; k < end; k++) {
            h ^= (unsigned char)s[k];
            h *= 1099511628211ULL;
        }
        lines[count].ptr = s + start;
        lines[count].len = end - start;
        lines[count].hash = h;
        count++;
    }
    *out_count = count;
    return lines;
}

static bool line_eq(const LineView *a, const LineView *b) {
    return a->hash == b->hash && a->len == b->len &&
           (a->len == 0 || memcmp(a->ptr, b->ptr, a->len) == 0);
}

static JsonVal *diff_text_lines(const char *left, size_t left_len, const char *right, size_t right_len) {
    size_t na = 0, nb = 0;
    LineView *la = split_lines(left, left_len, &na);
    LineView *lb = split_lines(right, right_len, &nb);

    /* Trim common prefix/suffix lines first so LCS table stays tiny for typical edits */
    size_t p = 0;
    while (p < na && p < nb && line_eq(&la[p], &lb[p])) p++;
    size_t s = 0;
    while (s < (na - p) && s < (nb - p) && line_eq(&la[na - 1 - s], &lb[nb - 1 - s])) s++;

    size_t ma = na - p - s;
    size_t mb = nb - p - s;

    /* Compute LCS matches on middle [p .. p+ma) vs [p .. p+mb) */
    int *match_a = (int *)malloc((ma ? ma : 1) * sizeof(int));
    for (size_t i = 0; i < ma; i++) match_a[i] = -1;

    if (ma > 0 && mb > 0 && ma * mb <= 4000000ULL) {
        size_t cols = mb + 1;
        int *dp = (int *)calloc((ma + 1) * cols, sizeof(int));
        if (dp) {
            for (size_t i = ma; i-- > 0;) {
                for (size_t j = mb; j-- > 0;) {
                    if (line_eq(&la[p + i], &lb[p + j])) {
                        dp[i * cols + j] = 1 + dp[(i + 1) * cols + (j + 1)];
                    } else {
                        int d1 = dp[(i + 1) * cols + j];
                        int d2 = dp[i * cols + (j + 1)];
                        dp[i * cols + j] = d1 >= d2 ? d1 : d2;
                    }
                }
            }
            size_t i = 0, j = 0;
            while (i < ma && j < mb) {
                if (line_eq(&la[p + i], &lb[p + j])) {
                    match_a[i] = (int)j;
                    i++; j++;
                } else if (dp[(i + 1) * cols + j] >= dp[i * cols + (j + 1)]) {
                    i++;
                } else {
                    j++;
                }
            }
            free(dp);
        }
    }

    JsonVal *rows = json_arr();
    int64_t added = 0, deleted = 0, changed = 0;

    /* Emit prefix equal rows */
    for (size_t k = 0; k < p; k++) {
        JsonVal *r = json_obj();
        json_obj_set(r, "tag", json_str("equal"));
        json_obj_set(r, "left", json_str_len(la[k].ptr, la[k].len));
        json_obj_set(r, "right", json_str_len(lb[k].ptr, lb[k].len));
        json_obj_set(r, "left_line", json_int((int64_t)k + 1));
        json_obj_set(r, "right_line", json_int((int64_t)k + 1));
        json_arr_push(rows, r);
    }

    /* Emit middle opcodes */
    size_t i = 0, j = 0;
    while (i < ma || j < mb) {
        size_t next_i = i, next_j = j;
        while (next_i < ma && match_a[next_i] < 0) next_i++;
        if (next_i < ma) next_j = (size_t)match_a[next_i];
        else next_j = mb;

        size_t del_cnt = next_i - i;
        size_t add_cnt = next_j - j;
        if (del_cnt > 0 || add_cnt > 0) {
            const char *tag = (del_cnt > 0 && add_cnt > 0) ? "replace"
                            : (del_cnt > 0 ? "delete" : "insert");
            deleted += (int64_t)del_cnt;
            added += (int64_t)add_cnt;
            size_t span = del_cnt > add_cnt ? del_cnt : add_cnt;
            for (size_t off = 0; off < span; off++) {
                JsonVal *r = json_obj();
                json_obj_set(r, "tag", json_str(tag));
                if (off < del_cnt) {
                    size_t ai = p + i + off;
                    json_obj_set(r, "left", json_str_len(la[ai].ptr, la[ai].len));
                    json_obj_set(r, "left_line", json_int((int64_t)ai + 1));
                } else {
                    json_obj_set(r, "left", json_null());
                    json_obj_set(r, "left_line", json_null());
                }
                if (off < add_cnt) {
                    size_t bj = p + j + off;
                    json_obj_set(r, "right", json_str_len(lb[bj].ptr, lb[bj].len));
                    json_obj_set(r, "right_line", json_int((int64_t)bj + 1));
                } else {
                    json_obj_set(r, "right", json_null());
                    json_obj_set(r, "right_line", json_null());
                }
                json_arr_push(rows, r);
                changed++;
            }
        }
        if (next_i < ma) {
            JsonVal *r = json_obj();
            json_obj_set(r, "tag", json_str("equal"));
            json_obj_set(r, "left", json_str_len(la[p + next_i].ptr, la[p + next_i].len));
            json_obj_set(r, "right", json_str_len(lb[p + next_j].ptr, lb[p + next_j].len));
            json_obj_set(r, "left_line", json_int((int64_t)(p + next_i) + 1));
            json_obj_set(r, "right_line", json_int((int64_t)(p + next_j) + 1));
            json_arr_push(rows, r);
            i = next_i + 1;
            j = next_j + 1;
        } else {
            i = ma;
            j = mb;
        }
    }

    /* Emit suffix equal rows */
    for (size_t k = 0; k < s; k++) {
        size_t ai = na - s + k;
        size_t bj = nb - s + k;
        JsonVal *r = json_obj();
        json_obj_set(r, "tag", json_str("equal"));
        json_obj_set(r, "left", json_str_len(la[ai].ptr, la[ai].len));
        json_obj_set(r, "right", json_str_len(lb[bj].ptr, lb[bj].len));
        json_obj_set(r, "left_line", json_int((int64_t)ai + 1));
        json_obj_set(r, "right_line", json_int((int64_t)bj + 1));
        json_arr_push(rows, r);
    }

    bool same_lines = (na == nb);
    if (same_lines) {
        for (size_t k = 0; k < na; k++) {
            if (!line_eq(&la[k], &lb[k])) { same_lines = false; break; }
        }
    }
    bool text_differs = (left_len != right_len) || (left_len > 0 && memcmp(left, right, left_len) != 0);

    free(match_a);
    free(la);
    free(lb);

    JsonVal *res = json_obj();
    json_obj_set(res, "kind", json_str("text"));
    json_obj_set(res, "rows", rows);
    json_obj_set(res, "added", json_int(added));
    json_obj_set(res, "deleted", json_int(deleted));
    json_obj_set(res, "changed", json_int(changed));
    json_obj_set(res, "newline_only", json_bool(text_differs && same_lines));
    return res;
}

JsonVal *ws_compare_images(const ImageRGBA *left, const ImageRGBA *right, Problem *prob) {
    int h = left->height > right->height ? left->height : right->height;
    int w = left->width > right->width ? left->width : right->width;

    ImageRGBA pa, pb, heat;
    if (!img_alloc(&pa, w, h) || !img_alloc(&pb, w, h) || !img_alloc(&heat, w, h)) {
        img_free(&pa); img_free(&pb); img_free(&heat);
        problem_set(prob, 500, "Out of memory comparing images.");
        return NULL;
    }

    for (int y = 0; y < left->height; y++) {
        memcpy(pa.pixels + (size_t)y * (size_t)w * 4u,
               left->pixels + (size_t)y * (size_t)left->width * 4u,
               (size_t)left->width * 4u);
    }
    for (int y = 0; y < right->height; y++) {
        memcpy(pb.pixels + (size_t)y * (size_t)w * 4u,
               right->pixels + (size_t)y * (size_t)right->width * 4u,
               (size_t)right->width * 4u);
    }

    size_t npx = (size_t)w * (size_t)h;
    uint8_t *changed_mask = (uint8_t *)calloc(npx, 1);
    uint8_t *union_mask = (uint8_t *)calloc(npx, 1);
    if (!changed_mask || !union_mask) {
        free(changed_mask); free(union_mask);
        img_free(&pa); img_free(&pb); img_free(&heat);
        problem_set(prob, 500, "Out of memory.");
        return NULL;
    }

    int64_t changed_pixels = 0, union_pixels = 0;
    for (int y = 0; y < h; y++) {
        bool in_a_y = (y < left->height);
        bool in_b_y = (y < right->height);
        for (int x = 0; x < w; x++) {
            size_t idx = (size_t)y * (size_t)w + (size_t)x;
            bool va = in_a_y && (x < left->width);
            bool vb = in_b_y && (x < right->width);
            bool uni = va || vb;
            uint8_t *a = pa.pixels + idx * 4u;
            uint8_t *b = pb.pixels + idx * 4u;
            uint8_t *hp = heat.pixels + idx * 4u;

            bool diff_px = memcmp(a, b, 4) != 0;
            bool chg = (diff_px || (va != vb)) && uni;
            if (uni) { union_mask[idx] = 1; union_pixels++; }
            if (chg) {
                changed_mask[idx] = 1;
                changed_pixels++;
                int mag = 0;
                for (int c = 0; c < 4; c++) {
                    int d = (int)a[c] - (int)b[c];
                    if (d < 0) d = -d;
                    if (d > mag) mag = d;
                }
                hp[0] = 184;
                hp[1] = (uint8_t)(100 - mag / 4);
                hp[2] = 65;
                hp[3] = 255;
            } else {
                hp[0] = 234;
                hp[1] = 234;
                hp[2] = 227;
                hp[3] = 255;
            }
        }
    }

    JsonVal *blocks = json_arr();
    int64_t total_blocks = 0;
    for (int y = 0; y < h; y += QUAD_BLOCK_SIZE) {
        int bh = (y + QUAD_BLOCK_SIZE <= h) ? QUAD_BLOCK_SIZE : (h - y);
        for (int x = 0; x < w; x += QUAD_BLOCK_SIZE) {
            int bw = (x + QUAD_BLOCK_SIZE <= w) ? QUAD_BLOCK_SIZE : (w - x);
            bool any_uni = false, any_chg = false;
            for (int dy = 0; dy < bh && (!any_uni || !any_chg); dy++) {
                size_t row = (size_t)(y + dy) * (size_t)w + (size_t)x;
                for (int dx = 0; dx < bw; dx++) {
                    if (union_mask[row + (size_t)dx]) any_uni = true;
                    if (changed_mask[row + (size_t)dx]) { any_chg = true; break; }
                }
            }
            if (!any_uni) continue;
            total_blocks++;
            if (any_chg) {
                JsonVal *blk = json_obj();
                json_obj_set(blk, "x", json_int(x));
                json_obj_set(blk, "y", json_int(y));
                json_obj_set(blk, "width", json_int(bw));
                json_obj_set(blk, "height", json_int(bh));
                json_arr_push(blocks, blk);
            }
        }
    }

    free(changed_mask);
    free(union_mask);

    char *heat_url = data_url_png(&heat, prob);
    char *left_url = heat_url ? data_url_png(&pa, prob) : NULL;
    char *right_url = left_url ? data_url_png(&pb, prob) : NULL;
    img_free(&heat); img_free(&pa); img_free(&pb);

    if (!heat_url || !left_url || !right_url) {
        free(heat_url); free(left_url); free(right_url);
        json_free(blocks);
        return NULL;
    }

    JsonVal *lsize = json_arr();
    json_arr_push(lsize, json_int(left->width));
    json_arr_push(lsize, json_int(left->height));
    JsonVal *rsize = json_arr();
    json_arr_push(rsize, json_int(right->width));
    json_arr_push(rsize, json_int(right->height));

    int64_t chg_blocks = (int64_t)blocks->u.arr.count;
    double px_pct = union_pixels > 0 ? 100.0 * (double)changed_pixels / (double)union_pixels : 0.0;
    double blk_pct = total_blocks > 0 ? 100.0 * (double)chg_blocks / (double)total_blocks : 0.0;

    JsonVal *res = json_obj();
    json_obj_set(res, "kind", json_str("image"));
    json_obj_set(res, "width", json_int(w));
    json_obj_set(res, "height", json_int(h));
    json_obj_set(res, "left_size", lsize);
    json_obj_set(res, "right_size", rsize);
    json_obj_set(res, "changed_pixels", json_int(changed_pixels));
    json_obj_set(res, "pixel_percent", json_double(px_pct));
    json_obj_set(res, "changed_blocks", json_int(chg_blocks));
    json_obj_set(res, "total_blocks", json_int(total_blocks));
    json_obj_set(res, "block_percent", json_double(blk_pct));
    json_obj_set(res, "blocks", blocks);
    json_obj_set(res, "heatmap", json_str(heat_url));
    json_obj_set(res, "left", json_str(left_url));
    json_obj_set(res, "right", json_str(right_url));

    free(heat_url); free(left_url); free(right_url);
    return res;
}

JsonVal *ws_compare(Workspace *ws, int64_t a_id, int64_t b_id, Problem *prob) {
    JsonVal *a = ws_version(ws, a_id, prob);
    if (!a) return NULL;
    JsonVal *b = ws_version(ws, b_id, prob);
    if (!b) { json_free(a); return NULL; }

    int64_t fid_a = 0, fid_b = 0;
    json_obj_get_int(a, "file_id", &fid_a);
    json_obj_get_int(b, "file_id", &fid_b);
    json_free(a); json_free(b);
    if (fid_a != fid_b) {
        problem_set(prob, 400, "Compare versions of the same file.");
        return NULL;
    }

    char *kind = NULL, *txt_a = NULL, *txt_b = NULL;
    size_t len_a = 0, len_b = 0;
    ImageRGBA img_a = {0}, img_b = {0};
    if (!ws_content(ws, a_id, &kind, NULL, &txt_a, &len_a, &img_a, prob)) return NULL;
    if (!ws_content(ws, b_id, NULL, NULL, &txt_b, &len_b, &img_b, prob)) {
        free(kind); free(txt_a); img_free(&img_a);
        return NULL;
    }

    JsonVal *res = NULL;
    if (kind && strcmp(kind, "text") == 0) {
        res = diff_text_lines(txt_a ? txt_a : "", len_a, txt_b ? txt_b : "", len_b);
    } else {
        res = ws_compare_images(&img_a, &img_b, prob);
    }

    free(kind);
    free(txt_a); free(txt_b);
    img_free(&img_a); img_free(&img_b);
    return res;
}

static bool collect_quad_leaves(Store *store, const char *key, int x, int y, StrMap *out_leaves, Problem *prob) {
    JsonVal *node = store_node(store, key, prob);
    if (!node) return false;
    int64_t w = 0, h = 0;
    json_obj_get_int(node, "width", &w);
    json_obj_get_int(node, "height", &h);
    const char *chunk = json_obj_get_str(node, "chunk", NULL);
    if (chunk) {
        char rect[64];
        snprintf(rect, sizeof(rect), "%d,%d,%lld,%lld", x, y, (long long)w, (long long)h);
        strmap_put(out_leaves, rect, xstrdup(key), strlen(key), free);
        json_free(node);
        return true;
    }
    JsonVal *children = json_obj_get(node, "children");
    QuadRegion regs[4];
    int nreg = quad_regions((int)w, (int)h, regs);
    bool ok = true;
    for (int i = 0; i < nreg && children && (size_t)i < children->u.arr.count; i++) {
        if (!collect_quad_leaves(store, children->u.arr.items[i]->u.str.ptr,
                                 x + regs[i].x, y + regs[i].y, out_leaves, prob)) {
            ok = false;
            break;
        }
    }
    json_free(node);
    return ok;
}

JsonVal *ws_picture_structure(Workspace *ws, int64_t version_id, int64_t against_id,
                              const ImageRGBA *draft_pixels, Problem *prob) {
    JsonVal *version = ws_version(ws, version_id, prob);
    if (!version) return NULL;
    JsonVal *original = ws_version(ws, against_id, prob);
    if (!original) { json_free(version); return NULL; }

    int64_t v_fid = 0, o_fid = 0;
    json_obj_get_int(version, "file_id", &v_fid);
    json_obj_get_int(original, "file_id", &o_fid);

    JsonVal *file = ws_file(ws, v_fid, prob);
    if (!file) { json_free(version); json_free(original); return NULL; }
    const char *kind = json_obj_get_str(file, "kind", NULL);
    if (v_fid != o_fid || !kind || (strcmp(kind, "image") != 0 && strcmp(kind, "city") != 0)) {
        json_free(file); json_free(version); json_free(original);
        problem_set(prob, 400, "Choose two versions of the same photo or city.");
        return NULL;
    }
    json_free(file);

    Store *store = draft_pixels ? store_open_preview(ws->store) : ws->store;
    char root[65], old_root[65];
    snprintf(old_root, 65, "%s", json_obj_get_str(original, "root", NULL));
    const char *v_root = json_obj_get_str(version, "root", NULL);

    if (draft_pixels) {
        if (!quad_build(store, draft_pixels, v_root, root, prob)) {
            store_close(store);
            json_free(version); json_free(original);
            return NULL;
        }
    } else {
        snprintf(root, 65, "%s", v_root);
    }
    json_free(version);
    json_free(original);

    StrMap before_leaves, current_leaves, all_nodes, old_nodes, dummy_c;
    strmap_init(&before_leaves, 128);
    strmap_init(&current_leaves, 128);
    strmap_init(&all_nodes, 128);
    strmap_init(&old_nodes, 128);
    strmap_init(&dummy_c, 64);

    bool ok = collect_quad_leaves(store, old_root, 0, 0, &before_leaves, prob) &&
              collect_quad_leaves(store, root, 0, 0, &current_leaves, prob) &&
              store_reachable(store, root, &all_nodes, &dummy_c, prob) &&
              store_reachable(store, old_root, &old_nodes, &dummy_c, prob);
    strmap_free(&dummy_c, NULL);

    if (!ok) {
        strmap_free(&before_leaves, free); strmap_free(&current_leaves, free);
        strmap_free(&all_nodes, NULL); strmap_free(&old_nodes, NULL);
        if (draft_pixels) store_close(store);
        return NULL;
    }

    int64_t unchanged = 0;
    for (size_t b = 0; b < current_leaves.bucket_count; b++) {
        for (MapEntry *e = current_leaves.buckets[b]; e; e = e->next) {
            MapEntry *be = strmap_get(&before_leaves, e->key);
            if (be && strcmp((const char *)be->val, (const char *)e->val) == 0) {
                unchanged++;
            }
        }
    }

    int64_t reused_nodes = 0;
    for (size_t b = 0; b < all_nodes.bucket_count; b++) {
        for (MapEntry *e = all_nodes.buckets[b]; e; e = e->next) {
            if (strmap_contains(&old_nodes, e->key)) reused_nodes++;
        }
    }

    JsonVal *node = store_node(store, root, prob);
    JsonVal *prev_node = store_node(store, old_root, prob);
    JsonVal *parts = json_arr();

    int64_t nw = 0, nh = 0, ow = 0, oh = 0;
    if (node && prev_node) {
        json_obj_get_int(node, "width", &nw);
        json_obj_get_int(node, "height", &nh);
        json_obj_get_int(prev_node, "width", &ow);
        json_obj_get_int(prev_node, "height", &oh);
        JsonVal *ch = json_obj_get(node, "children");
        JsonVal *och = json_obj_get(prev_node, "children");
        if (ch && ch->type == JSON_ARRAY) {
            QuadRegion regs[4];
            int nreg = quad_regions((int)nw, (int)nh, regs);
            bool same_shape = (nw == ow && nh == oh);
            for (int i = 0; i < nreg && (size_t)i < ch->u.arr.count; i++) {
                const char *cid = ch->u.arr.items[i]->u.str.ptr;
                bool same = same_shape && och && och->type == JSON_ARRAY &&
                            (size_t)i < och->u.arr.count &&
                            strcmp(cid, och->u.arr.items[i]->u.str.ptr) == 0;
                char label[32];
                if (ch->u.arr.count == 2) {
                    if (nw == 1) snprintf(label, sizeof(label), "%s", regs[i].y == 0 ? "Top" : "Bottom");
                    else snprintf(label, sizeof(label), "%s", regs[i].x == 0 ? "Left" : "Right");
                } else {
                    snprintf(label, sizeof(label), "%s%s",
                             regs[i].y == 0 ? "Top " : "Bottom ",
                             regs[i].x == 0 ? "left" : "right");
                }
                JsonVal *p = json_obj();
                json_obj_set(p, "id", json_str(cid));
                json_obj_set(p, "label", json_str(label));
                json_obj_set(p, "x", json_int(regs[i].x));
                json_obj_set(p, "y", json_int(regs[i].y));
                json_obj_set(p, "width", json_int(regs[i].w));
                json_obj_set(p, "height", json_int(regs[i].h));
                json_obj_set(p, "changed", json_bool(!same));
                json_arr_push(parts, p);
            }
        }
    }
    json_free(node);
    json_free(prev_node);

    JsonVal *res = json_obj();
    json_obj_set(res, "root", json_str(root));
    json_obj_set(res, "old_root", json_str(old_root));
    json_obj_set(res, "changed", json_bool(strcmp(root, old_root) != 0));
    json_obj_set(res, "parts", parts);
    json_obj_set(res, "total_blocks", json_int((int64_t)current_leaves.count));
    json_obj_set(res, "changed_blocks", json_int((int64_t)current_leaves.count - unchanged));
    json_obj_set(res, "unchanged_blocks", json_int(unchanged));
    json_obj_set(res, "new_nodes", json_int((int64_t)all_nodes.count - reused_nodes));
    json_obj_set(res, "reused_nodes", json_int(reused_nodes));
    json_obj_set(res, "draft", json_bool(draft_pixels != NULL));
    json_obj_set(res, "width", json_int(nw));
    json_obj_set(res, "height", json_int(nh));

    strmap_free(&before_leaves, free);
    strmap_free(&current_leaves, free);
    strmap_free(&all_nodes, NULL);
    strmap_free(&old_nodes, NULL);
    if (draft_pixels) store_close(store);
    return res;
}

static bool read_entire_file(const char *path, uint8_t **out_buf, size_t *out_len) {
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
    *out_buf = buf;
    *out_len = n;
    return true;
}

static void city_fill_rect(ImageRGBA *img, int x, int y, int w, int h,
                           uint8_t r, uint8_t g, uint8_t b) {
    for (int dy = 0; dy < h; dy++) {
        for (int dx = 0; dx < w; dx++) {
            int px = x + dx, py = y + dy;
            if (px < 0 || py < 0 || px >= img->width || py >= img->height) continue;
            uint8_t *p = img->pixels + ((size_t)py * (size_t)img->width + (size_t)px) * 4u;
            p[0] = r; p[1] = g; p[2] = b; p[3] = 255;
        }
    }
}

/* Tile codes: 0=grass, 1=road, 2=house, 3=building, 4=tree, 5=lake */
static void draw_city_tile_32(ImageRGBA *img, int gx, int gy, int kind) {
    int ox = gx * 32, oy = gy * 32;
    /* Base meadow grass (#78a85a) with subtle checkerboard texture */
    city_fill_rect(img, ox, oy, 32, 32, 0x78, 0xa8, 0x5a);
    city_fill_rect(img, ox + 5, oy + 7, 2, 2, 0x6b, 0x9b, 0x4e);
    city_fill_rect(img, ox + 22, oy + 20, 2, 2, 0x85, 0xb5, 0x66);
    if (kind == 0) return;

    if (kind == 1) { /* Road */
        city_fill_rect(img, ox, oy, 32, 32, 0x4b, 0x52, 0x5a);
        city_fill_rect(img, ox, oy, 32, 2, 0xc8, 0xcd, 0xd2);
        city_fill_rect(img, ox, oy + 30, 32, 2, 0xc8, 0xcd, 0xd2);
        city_fill_rect(img, ox + 4, oy + 15, 8, 2, 0xe8, 0xc5, 0x5a);
        city_fill_rect(img, ox + 20, oy + 15, 8, 2, 0xe8, 0xc5, 0x5a);
    } else if (kind == 2) { /* House */
        city_fill_rect(img, ox + 6, oy + 13, 20, 14, 0xf3, 0xea, 0xd8);
        for (int row = 0; row < 10; row++) {
            city_fill_rect(img, ox + 4 + (9 - row) / 2, oy + 4 + row, 24 - (9 - row), 1, 0xc4, 0x65, 0x45);
        }
        city_fill_rect(img, ox + 14, oy + 19, 4, 8, 0x6d, 0x4c, 0x3d);
        city_fill_rect(img, ox + 8, oy + 16, 4, 4, 0x89, 0xc2, 0xd9);
        city_fill_rect(img, ox + 20, oy + 16, 4, 4, 0x89, 0xc2, 0xd9);
    } else if (kind == 3) { /* Building / Tower */
        city_fill_rect(img, ox + 2, oy + 2, 28, 28, 0x9a, 0xa1, 0xa8);
        city_fill_rect(img, ox + 5, oy + 4, 22, 25, 0x52, 0x64, 0x77);
        city_fill_rect(img, ox + 5, oy + 3, 22, 2, 0x39, 0x46, 0x54);
        for (int wy = 7; wy <= 22; wy += 5) {
            for (int wx = 8; wx <= 21; wx += 5) {
                city_fill_rect(img, ox + wx, oy + wy, 3, 3, 0xf5, 0xd0, 0x61);
            }
        }
    } else if (kind == 4) { /* Tree */
        city_fill_rect(img, ox + 14, oy + 20, 4, 8, 0x6e, 0x4b, 0x32);
        city_fill_rect(img, ox + 7, oy + 11, 18, 11, 0x3b, 0x7a, 0x3e);
        city_fill_rect(img, ox + 9, oy + 6, 14, 9, 0x4e, 0x96, 0x4f);
        city_fill_rect(img, ox + 12, oy + 4, 8, 5, 0x67, 0xb0, 0x64);
    } else if (kind == 5) { /* Lake */
        city_fill_rect(img, ox, oy, 32, 32, 0x3b, 0x8e, 0xc2);
        city_fill_rect(img, ox + 5, oy + 8, 10, 2, 0x7c, 0xc3, 0xeb);
        city_fill_rect(img, ox + 16, oy + 19, 10, 2, 0x7c, 0xc3, 0xeb);
        city_fill_rect(img, ox + 7, oy + 25, 8, 2, 0x7c, 0xc3, 0xeb);
    }
}

static void draw_city_grid(ImageRGBA *img, const int grid[16][16]) {
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 16; x++) {
            draw_city_tile_32(img, x, y, grid[y][x]);
        }
    }
}

static bool seed_demo_city(Workspace *ws, JsonVal *files, Problem *prob) {
    for (size_t j = 0; j < files->u.arr.count; j++) {
        const char *k = json_obj_get_str(files->u.arr.items[j], "kind", NULL);
        if (k && strcmp(k, "city") == 0) return true;
    }

    int g[16][16];
    memset(g, 0, sizeof(g));
    /* v1: Empty meadow with a gentle river on the right-bottom edge */
    for (int i = 0; i < 6; i++) {
        g[10 + i][11] = 5;
        g[10 + i][12] = 5;
    }
    g[9][12] = 5; g[9][13] = 5; g[8][13] = 5; g[8][14] = 5; g[7][14] = 5; g[7][15] = 5;

    ImageRGBA img = {0};
    if (!img_alloc(&img, 512, 512)) return false;
    draw_city_grid(&img, g);

    JsonVal *created = ws_create_city(ws, "Riverdale Valley", &img, 512LL * 512LL * 4LL, prob);
    if (!created) { img_free(&img); return false; }
    int64_t fid = 0, main_bid = 0, v1 = 0;
    json_obj_get_int(created, "file_id", &fid);
    json_obj_get_int(created, "branch_id", &main_bid);
    json_obj_get_int(created, "version_id", &v1);
    json_free(created);

    /* v2: Village crossroads (shared foundation before Eco vs Industrial split) */
    for (int x = 2; x <= 10; x++) g[7][x] = 1;
    for (int y = 4; y <= 11; y++) g[y][6] = 1;
    g[6][4] = 2; g[6][5] = 2; g[8][4] = 2; g[8][5] = 2;
    g[5][3] = 4; g[5][4] = 4; g[9][3] = 4;
    draw_city_grid(&img, g);
    JsonVal *s2 = ws_save_image(ws, fid, main_bid, v1, &img, "Village crossroads & first homes", prob);
    if (!s2) { img_free(&img); return false; }
    int64_t v2 = 0;
    json_obj_get_int(s2, "version_id", &v2);
    json_free(s2);

    /* Save industrial branch grid copy before mutating g for Eco */
    int g_ind[16][16];
    memcpy(g_ind, g, sizeof(g));

    /* v3 (main -> Eco-friendly city): parks, forest groves, small lake, cottages */
    for (int y = 2; y <= 4; y++) for (int x = 8; x <= 12; x++) g[y][x] = 4;
    g[3][9] = 5; g[3][10] = 5; g[4][9] = 5; g[4][10] = 5;
    g[6][8] = 2; g[6][9] = 2; g[8][8] = 2; g[8][9] = 2;
    g[10][5] = 4; g[11][5] = 4; g[10][7] = 4; g[11][7] = 4;
    draw_city_grid(&img, g);
    JsonVal *s3 = ws_save_image(ws, fid, main_bid, v2, &img, "Eco-friendly city: forest park & lake", prob);
    if (!s3) { img_free(&img); return false; }
    json_free(s3);

    /* Fork Industrial branch from v2 */
    JsonVal *b_ind = ws_create_branch(ws, fid, v2, "industrial-city", prob);
    if (!b_ind) { img_free(&img); return false; }
    int64_t ind_bid = 0;
    json_obj_get_int(b_ind, "branch_id", &ind_bid);
    json_free(b_ind);

    for (int x = 1; x <= 13; x++) g_ind[6][x] = 1;
    for (int y = 2; y <= 5; y++) g_ind[y][9] = 1;
    g_ind[4][7] = 3; g_ind[4][8] = 3; g_ind[5][7] = 3; g_ind[5][8] = 3;
    g_ind[4][10] = 3; g_ind[5][10] = 3; g_ind[8][7] = 3; g_ind[8][8] = 3; g_ind[9][7] = 3;
    draw_city_grid(&img, g_ind);
    JsonVal *s4 = ws_save_image(ws, fid, ind_bid, v2, &img, "Industrial city: towers & avenue", prob);
    img_free(&img);
    if (!s4) return false;
    json_free(s4);
    return true;
}

bool ws_seed_demo(Workspace *ws, const char *static_demo_dir, Problem *prob) {
    JsonVal *files = ws_files(ws, prob);
    if (!files) return false;

    for (int i = 0; i < 3; i++) {
        bool exists = false;
        for (size_t j = 0; j < files->u.arr.count; j++) {
            const char *fname = json_obj_get_str(files->u.arr.items[j], "name", NULL);
            if (fname && strcmp(fname, DEMO_PHOTOS[i].name) == 0) {
                exists = true;
                break;
            }
        }
        if (exists) continue;

        char full_path[1024];
        snprintf(full_path, sizeof(full_path), "%s/%s", static_demo_dir, DEMO_PHOTOS[i].asset);
        uint8_t *payload = NULL;
        size_t plen = 0;
        if (!read_entire_file(full_path, &payload, &plen)) continue;

        ImageRGBA img = {0};
        if (!img_decode(payload, plen, true, &img, prob)) {
            free(payload);
            json_free(files);
            return false;
        }
        JsonVal *created = ws_create_image(ws, DEMO_PHOTOS[i].name, &img, (int64_t)plen, prob);
        free(payload);
        if (!created) {
            img_free(&img);
            json_free(files);
            return false;
        }

        int64_t fid = 0, bid = 0, vid = 0;
        json_obj_get_int(created, "file_id", &fid);
        json_obj_get_int(created, "branch_id", &bid);
        json_obj_get_int(created, "version_id", &vid);
        json_free(created);

        int w = img.width, h = img.height;
        const char *desc = "";
        if (i == 0) {
            int cx = (int)(w * 0.35), cy = (int)(h * 0.73);
            int rad = (int)(w * 0.055);
            if (rad < 12) rad = 12;
            img_draw_circle_outline(&img, cx, cy, rad, 5, 0xea, 0xa6, 0x58, 0xff);
            desc = "Demo edit: highlighted the boat";
        } else if (i == 1) {
            int x0 = (int)(w * 0.64), y0 = (int)(h * 0.72);
            int x1 = (int)(w * 0.88), y1 = (int)(h * 0.84);
            img_draw_rounded_rect(&img, x0, y0, x1, y1, 8, 0xf3, 0xe9, 0xd7, 0xff);
            int fsz = (int)(w * 0.018);
            if (fsz < 12) fsz = 12;
            img_draw_text(&img, (int)(w * 0.67), (int)(h * 0.76), "FOREST WALK", fsz, 0x3c, 0x50, 0x39, 0xff);
            desc = "Demo edit: added a small label";
        } else {
            img_to_grayscale(&img);
            desc = "Demo edit: black and white";
        }

        JsonVal *saved = ws_save_image(ws, fid, bid, vid, &img, desc, prob);
        img_free(&img);
        if (!saved) {
            json_free(files);
            return false;
        }
        json_free(saved);
    }

    bool city_ok = seed_demo_city(ws, files, prob);

    /* Seed demo text file (Field notes.md) if not present */
    bool has_notes = false;
    for (size_t j = 0; j < files->u.arr.count; j++) {
        const char *fname = json_obj_get_str(files->u.arr.items[j], "name", NULL);
        if (fname && strcmp(fname, "Field notes.md") == 0) {
            has_notes = true;
            break;
        }
    }
    if (city_ok && !has_notes) {
        const char *notes_v1 =
            "# Field Notes — Alpine Ridge\n\n"
            "## Day 1: Trailhead & Base Camp\n"
            "- Elevation: 1,840 m\n"
            "- Weather: Clear sky, light westerly breeze\n"
            "- Route: North ridge path above the glacial lake\n";
        const char *notes_v2 =
            "# Field Notes — Alpine Ridge\n\n"
            "## Day 1: Trailhead & Base Camp\n"
            "- Elevation: 1,840 m (camp set near timberline)\n"
            "- Weather: Clear sky, light westerly breeze\n"
            "- Route: North ridge path above the glacial lake\n\n"
            "## Day 2: Summit Traverse\n"
            "- Crossed the upper snowfield at 06:30\n"
            "- Logged 3 reference photos for the archive\n";
        JsonVal *t1 = ws_create_text(ws, "Field notes.md", notes_v1, strlen(notes_v1), (int64_t)strlen(notes_v1), prob);
        if (t1) {
            int64_t fid = 0, bid = 0, vid = 0;
            json_obj_get_int(t1, "file_id", &fid);
            json_obj_get_int(t1, "branch_id", &bid);
            json_obj_get_int(t1, "version_id", &vid);
            json_free(t1);
            JsonVal *t2 = ws_save_text(ws, fid, bid, vid, notes_v2, strlen(notes_v2), "Added Day 2 summit notes", prob);
            if (t2) json_free(t2);
        }
    }

    json_free(files);
    return city_ok;
}

bool ws_delete_file(Workspace *ws, int64_t file_id, Problem *prob) {
    sqlite3 *db = ws->store->db;
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db, "SELECT 1 FROM files WHERE id=?", -1, &stmt, NULL) != SQLITE_OK) {
        problem_set(prob, 500, "Database error.");
        return false;
    }
    sqlite3_bind_int64(stmt, 1, file_id);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_ROW) {
        problem_set(prob, 404, "File not found.");
        return false;
    }

    char *err = NULL;
    if (sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, &err) != SQLITE_OK) {
        sqlite3_free(err);
        problem_set(prob, 500, "Failed to start delete transaction.");
        return false;
    }

    const char *sqls[] = {
        "UPDATE branches SET head=NULL WHERE file_id=?",
        "UPDATE versions SET parent_id=NULL WHERE file_id=?",
        "DELETE FROM versions WHERE file_id=?",
        "DELETE FROM branches WHERE file_id=?",
        "DELETE FROM files WHERE id=?"
    };
    for (size_t i = 0; i < sizeof(sqls) / sizeof(sqls[0]); i++) {
        if (sqlite3_prepare_v2(db, sqls[i], -1, &stmt, NULL) != SQLITE_OK) {
            sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
            problem_set(prob, 500, "Failed to prepare delete query.");
            return false;
        }
        sqlite3_bind_int64(stmt, 1, file_id);
        rc = sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        if (rc != SQLITE_DONE) {
            sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
            problem_set(prob, 500, "Failed to delete file records.");
            return false;
        }
    }

    if (sqlite3_exec(db, "COMMIT", NULL, NULL, &err) != SQLITE_OK) {
        sqlite3_free(err);
        sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
        problem_set(prob, 500, "Failed to commit delete.");
        return false;
    }

    store_prune_unreferenced(ws->store, prob);
    return true;
}
