#ifndef CHRONOVA_STORE_H
#define CHRONOVA_STORE_H

#include "common.h"
#include "json.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct sqlite3 sqlite3;

/* Simple hash set / hash map keyed by string (e.g. 64-char SHA-256 hex IDs) */
typedef struct MapEntry {
    char *key;
    void *val;
    size_t len;
    uint64_t hash;
    struct MapEntry *next;
} MapEntry;

typedef struct {
    MapEntry **buckets;
    size_t bucket_count;
    size_t count;
} StrMap;

void strmap_init(StrMap *m, size_t initial_buckets);
void strmap_free(StrMap *m, void (*free_val)(void *));
bool strmap_put(StrMap *m, const char *key, void *val, size_t len, void (*free_val)(void *));
MapEntry *strmap_get(const StrMap *m, const char *key);
bool strmap_del(StrMap *m, const char *key, void (*free_val)(void *));
bool strmap_contains(const StrMap *m, const char *key);

typedef struct Store {
    sqlite3 *db;
    struct Store *base; /* Non-NULL only for PreviewStore */
    StrMap nodes;       /* key -> char* (canonical JSON string) */
    StrMap chunks;      /* key -> uint8_t* (payload bytes), len stored in MapEntry.len */
} Store;

Store *store_open(const char *path, Problem *prob);
Store *store_open_preview(Store *base);
void store_close(Store *s);

bool store_put_chunk(Store *s, const uint8_t *payload, size_t len, char out_key[65], Problem *prob);
bool store_chunk(Store *s, const char *key, const uint8_t **out_data, size_t *out_len, Problem *prob);

bool store_put_node(Store *s, const JsonVal *node, char out_key[65], Problem *prob);
/* Returns cached canonical JSON string (owned by Store, do not free) */
bool store_node_raw(Store *s, const char *key, const char **out_json, size_t *out_len, Problem *prob);
/* Parses cached canonical JSON into a fresh JsonVal* (caller frees with json_free) */
JsonVal *store_node(Store *s, const char *key, Problem *prob);

bool store_reachable(Store *s, const char *root, StrMap *out_nodes, StrMap *out_chunks, Problem *prob);
bool store_prune_unreferenced(Store *s, Problem *prob);

#endif
