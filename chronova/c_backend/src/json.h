#ifndef CHRONOVA_JSON_H
#define CHRONOVA_JSON_H

#include "common.h"
#include <stdint.h>
#include <stdbool.h>

typedef enum {
    JSON_NULL,
    JSON_BOOL,
    JSON_INT,
    JSON_DOUBLE,
    JSON_STRING,
    JSON_ARRAY,
    JSON_OBJECT
} JsonType;

typedef struct JsonVal JsonVal;

typedef struct {
    char *key;
    JsonVal *val;
} JsonKV;

struct JsonVal {
    JsonType type;
    union {
        bool boolean;
        int64_t integer;
        double number;
        struct {
            char *ptr;
            size_t len;
        } str;
        struct {
            JsonVal **items;
            size_t count;
            size_t cap;
        } arr;
        struct {
            JsonKV *entries;
            size_t count;
            size_t cap;
        } obj;
    } u;
};

JsonVal *json_null(void);
JsonVal *json_bool(bool b);
JsonVal *json_int(int64_t v);
JsonVal *json_double(double d);
JsonVal *json_str(const char *s);
JsonVal *json_str_len(const char *s, size_t len);
JsonVal *json_arr(void);
JsonVal *json_obj(void);

bool json_arr_push(JsonVal *arr, JsonVal *item);
bool json_obj_set(JsonVal *obj, const char *key, JsonVal *val);
JsonVal *json_obj_get(const JsonVal *obj, const char *key);
const char *json_obj_get_str(const JsonVal *obj, const char *key, size_t *out_len);
bool json_obj_get_int(const JsonVal *obj, const char *key, int64_t *out_val);

void json_free(JsonVal *v);
JsonVal *json_clone(const JsonVal *v);

/* Parse JSON text. Returns NULL on syntax error. */
JsonVal *json_parse(const char *text, size_t len);

/* Serialize to JSON. If canonical is true, object keys are sorted lexicographically. */
char *json_stringify(const JsonVal *v, bool canonical, size_t *out_len);

#endif
