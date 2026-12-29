#include "common.h"
#include "sha256.h"
#include "base64.h"
#include "json.h"
#include "image.h"
#include "persistent_tree.h"
#include "store.h"
#include "rope.h"
#include "quadtree.h"
#include "workspace.h"
#include "http_server.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_passed = 0;

#define RUN_TEST(fn) do { \
    printf("  %-44s", #fn); \
    fn(); \
    printf("OK\n"); \
    g_passed++; \
} while (0)

static void test_sha256(void) {
    char hex[65];
    sha256_hex("", 0, hex);
    assert(strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0);
    sha256_hex("abc", 3, hex);
    assert(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);
}

static void test_base64(void) {
    const uint8_t raw[] = "Chronova C backend!";
    size_t elen = 0, dlen = 0;
    char *enc = base64_encode(raw, sizeof(raw) - 1, &elen);
    assert(enc != NULL);
    uint8_t *dec = base64_decode(enc, elen, &dlen);
    assert(dec != NULL && dlen == sizeof(raw) - 1);
    assert(memcmp(dec, raw, dlen) == 0);
    free(enc);
    free(dec);

    assert(base64_decode("abc", 3, &dlen) == NULL);
    assert(base64_decode("ab*d", 4, &dlen) == NULL);
    assert(base64_decode("a=cd", 4, &dlen) == NULL);
}

static void test_json_canonical(void) {
    const char *input = "{ \"z\": 1, \"a\": \"Hello \\u4e16\\u754c \\uD83D\\uDE42\", \"m\": [true, false, null] }";
    JsonVal *v = json_parse(input, strlen(input));
    assert(v != NULL);
    size_t len = 0;
    char *canon = json_stringify(v, true, &len);
    assert(canon != NULL);
    /* Must match Python json.dumps(..., sort_keys=True, separators=(",", ":"), ensure_ascii=False) */
    const char *expected = "{\"a\":\"Hello \xe4\xb8\x96\xe7\x95\x8c \xf0\x9f\x99\x82\",\"m\":[true,false,null],\"z\":1}";
    assert(strcmp(canon, expected) == 0);
    free(canon);
    json_free(v);
}

static void test_persistent_binary_tree(void) {
    const char *vals[4] = { "A", "B", "C", "D" };
    PTNode *orig = pt_build(vals, 4);
    assert(orig != NULL && orig->size == 4);
    PTNode *edited = pt_replace(orig, 2, "X");
    assert(edited != NULL && edited != orig);
    assert(orig->left == edited->left);
    assert(orig->right->right == edited->right->right);
    assert(orig->right != edited->right);
    assert(strcmp(pt_get(orig, 2), "C") == 0);
    assert(strcmp(pt_get(edited, 2), "X") == 0);

    PTNode *same = pt_replace(orig, 2, "C");
    assert(same == orig);
    pt_release(same);

    const PTNode **nodes = NULL;
    assert(pt_collect_nodes(orig, &nodes) == 7);
    free(nodes);

    const char **rec = NULL;
    size_t rcnt = 0;
    assert(pt_reconstruct(edited, &rec, &rcnt) && rcnt == 4);
    assert(strcmp(rec[0], "A") == 0 && strcmp(rec[2], "X") == 0);
    free(rec);

    pt_release(edited);
    pt_release(orig);
}

static void test_rope_utf8_and_avl(void) {
    Problem prob = {0};
    Store *s = store_open(":memory:", &prob);
    assert(s != NULL);

    /* Build > 500 codepoints with multi-byte UTF-8 */
    Buf big;
    buf_init(&big);
    for (int i = 0; i < 60; i++) {
        buf_append_str(&big, "Line \xe4\xb8\x96\xe7\x95\x8c🙂!\n");
    }
    char root1[65], root2[65];
    assert(rope_build(s, big.data, big.len, root1, &prob));
    size_t rlen = 0;
    assert(rope_length(s, root1, &rlen, &prob));
    assert(rlen == utf8_strlen(big.data, big.len));

    /* Update middle */
    Buf edited;
    buf_init(&edited);
    buf_append(&edited, big.data, big.len / 2);
    buf_append_str(&edited, "[EDITED]");
    buf_append(&edited, big.data + big.len / 2, big.len - big.len / 2);

    assert(rope_update(s, root1, edited.data, edited.len, root2, &prob));
    char *rec = NULL;
    size_t rec_len = 0;
    assert(rope_reconstruct(s, root2, &rec, &rec_len, &prob));
    assert(rec_len == edited.len && memcmp(rec, edited.data, rec_len) == 0);
    free(rec);

    /* Verify original root1 still intact */
    assert(rope_reconstruct(s, root1, &rec, &rec_len, &prob));
    assert(rec_len == big.len && memcmp(rec, big.data, rec_len) == 0);
    free(rec);

    buf_free(&big);
    buf_free(&edited);
    store_close(s);
}

static void test_quadtree_and_sharing(void) {
    Problem prob = {0};
    Store *s = store_open(":memory:", &prob);
    assert(s != NULL);

    ImageRGBA img = {0};
    assert(img_alloc(&img, 73, 55));
    for (int y = 0; y < img.height; y++) {
        for (int x = 0; x < img.width; x++) {
            uint8_t *p = img.pixels + ((size_t)y * img.width + x) * 4;
            p[0] = (uint8_t)(x * 3); p[1] = (uint8_t)(y * 4); p[2] = 120; p[3] = 255;
        }
    }

    char r1[65], r2[65];
    assert(quad_build(s, &img, NULL, r1, &prob));

    /* Modify a single pixel in top-left 32x32 region */
    img.pixels[0] ^= 0xFF;
    assert(quad_build(s, &img, r1, r2, &prob));
    assert(strcmp(r1, r2) != 0);

    ImageRGBA rec = {0};
    assert(quad_reconstruct(s, r2, &rec, &prob));
    assert(rec.width == 73 && rec.height == 55);
    assert(memcmp(rec.pixels, img.pixels, (size_t)73 * 55 * 4) == 0);

    StrMap n1, n2, c1, c2;
    strmap_init(&n1, 32); strmap_init(&n2, 32);
    strmap_init(&c1, 32); strmap_init(&c2, 32);
    assert(store_reachable(s, r1, &n1, &c1, &prob));
    assert(store_reachable(s, r2, &n2, &c2, &prob));
    size_t shared = 0;
    for (size_t b = 0; b < n2.bucket_count; b++) {
        for (MapEntry *e = n2.buckets[b]; e; e = e->next) {
            if (strmap_contains(&n1, e->key)) shared++;
        }
    }
    assert(shared > 0);

    strmap_free(&n1, NULL); strmap_free(&n2, NULL);
    strmap_free(&c1, NULL); strmap_free(&c2, NULL);
    img_free(&rec);
    img_free(&img);
    store_close(s);
}

static void test_image_png_roundtrip(void) {
    Problem prob = {0};
    ImageRGBA src = {0};
    assert(img_alloc(&src, 40, 30));
    for (int i = 0; i < 40 * 30; i++) {
        src.pixels[i * 4 + 0] = (uint8_t)(i % 251);
        src.pixels[i * 4 + 1] = 80;
        src.pixels[i * 4 + 2] = 200;
        src.pixels[i * 4 + 3] = 255;
    }
    uint8_t *png = NULL;
    size_t plen = 0;
    assert(img_encode_png(&src, &png, &plen, &prob));
    assert(plen > 8 && png[0] == 0x89 && png[1] == 'P' && png[2] == 'N' && png[3] == 'G');

    ImageRGBA dst = {0};
    assert(img_decode(png, plen, false, &dst, &prob));
    assert(dst.width == 40 && dst.height == 30);
    assert(memcmp(src.pixels, dst.pixels, 40 * 30 * 4) == 0);

    free(png);
    img_free(&src);
    img_free(&dst);
}

static void test_http_api_workflow(void) {
    Problem prob = {0};
    Store *store = store_open(":memory:", &prob);
    assert(store != NULL);

    ServerConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    snprintf(cfg.db_path, sizeof(cfg.db_path), ":memory:");
    cfg.port = 5050;

    HttpResponse resp;

    /* 1. Cross-origin POST rejected with 403 */
    http_dispatch(&cfg, store, "POST", "/api/files", "application/json",
                  "http://evil.example", "127.0.0.1:5050", (const uint8_t *)"{}", 2, &resp);
    assert(resp.status == 403);
    http_response_free(&resp);

    /* 2. Multipart upload of a text file */
    const char *mp_body =
        "--BOUND\r\n"
        "Content-Disposition: form-data; name=\"file\"; filename=\"notes.txt\"\r\n"
        "Content-Type: text/plain\r\n\r\n"
        "alpha\nbeta\ngamma\n"
        "\r\n--BOUND--\r\n";
    http_dispatch(&cfg, store, "POST", "/api/files", "multipart/form-data; boundary=BOUND",
                  "http://127.0.0.1:5050", "127.0.0.1:5050",
                  (const uint8_t *)mp_body, strlen(mp_body), &resp);
    assert(resp.status == 201);
    JsonVal *created = json_parse((const char *)resp.body, resp.body_len);
    assert(created != NULL);
    int64_t fid = 0, bid = 0, v1 = 0;
    assert(json_obj_get_int(created, "file_id", &fid));
    assert(json_obj_get_int(created, "branch_id", &bid));
    assert(json_obj_get_int(created, "version_id", &v1));
    json_free(created);
    http_response_free(&resp);

    /* 3. Save version 2 */
    const char *save_json = "{\"branch_id\":1,\"base_version\":1,\"text\":\"alpha\\nBETA\\ngamma\\ndelta\\n\",\"message\":\"Edit beta\"}";
    http_dispatch(&cfg, store, "POST", "/api/files/1/versions", "application/json",
                  NULL, "127.0.0.1:5050", (const uint8_t *)save_json, strlen(save_json), &resp);
    assert(resp.status == 201);
    http_response_free(&resp);

    /* 4. Stale base_version returns 409 */
    http_dispatch(&cfg, store, "POST", "/api/files/1/versions", "application/json",
                  NULL, "127.0.0.1:5050", (const uint8_t *)save_json, strlen(save_json), &resp);
    assert(resp.status == 409);
    http_response_free(&resp);

    /* 5. Compare v1 and v2 */
    http_dispatch(&cfg, store, "GET", "/api/compare?a=1&b=2", "", NULL, "127.0.0.1:5050", NULL, 0, &resp);
    assert(resp.status == 200);
    JsonVal *cmp = json_parse((const char *)resp.body, resp.body_len);
    assert(cmp != NULL);
    int64_t added = 0, deleted = 0;
    assert(json_obj_get_int(cmp, "added", &added) && added == 2);
    assert(json_obj_get_int(cmp, "deleted", &deleted) && deleted == 1);
    json_free(cmp);
    http_response_free(&resp);

    /* 6. Analytics */
    http_dispatch(&cfg, store, "GET", "/api/files/1/analytics", "", NULL, "127.0.0.1:5050", NULL, 0, &resp);
    assert(resp.status == 200);
    JsonVal *ana = json_parse((const char *)resp.body, resp.body_len);
    int64_t vers = 0;
    assert(ana && json_obj_get_int(ana, "versions", &vers) && vers == 2);
    json_free(ana);
    http_response_free(&resp);

    /* 7. Tree inspection */
    http_dispatch(&cfg, store, "GET", "/api/versions/2/tree?depth=5", "", NULL, "127.0.0.1:5050", NULL, 0, &resp);
    assert(resp.status == 200);
    http_response_free(&resp);

    /* 8. Image upload + picture-structure draft preview */
    ImageRGBA img = {0};
    assert(img_alloc(&img, 64, 64));
    uint8_t *png = NULL;
    size_t plen = 0;
    assert(img_encode_png(&img, &png, &plen, &prob));

    Buf mimg;
    buf_init(&mimg);
    buf_append_str(&mimg, "--IMGBND\r\nContent-Disposition: form-data; name=\"file\"; filename=\"pic.png\"\r\nContent-Type: image/png\r\n\r\n");
    buf_append(&mimg, png, plen);
    buf_append_str(&mimg, "\r\n--IMGBND--\r\n");

    http_dispatch(&cfg, store, "POST", "/api/files", "multipart/form-data; boundary=IMGBND",
                  NULL, "127.0.0.1:5050", (const uint8_t *)mimg.data, mimg.len, &resp);
    assert(resp.status == 201);
    JsonVal *ic = json_parse((const char *)resp.body, resp.body_len);
    int64_t ivid = 0;
    assert(ic && json_obj_get_int(ic, "version_id", &ivid));
    json_free(ic);
    http_response_free(&resp);
    buf_free(&mimg);

    /* Draft preview with modified pixel */
    img.pixels[0] = 255; img.pixels[3] = 255;
    free(png);
    assert(img_encode_png(&img, &png, &plen, &prob));
    char *b64 = base64_encode(png, plen, NULL);
    Buf pjson;
    buf_init(&pjson);
    char hdr_buf[128];
    snprintf(hdr_buf, sizeof(hdr_buf), "{\"version_id\":%lld,\"against\":%lld,\"image\":\"data:image/png;base64,",
             (long long)ivid, (long long)ivid);
    buf_append_str(&pjson, hdr_buf);
    buf_append_str(&pjson, b64);
    buf_append_str(&pjson, "\"}");
    free(b64);
    free(png);
    img_free(&img);

    http_dispatch(&cfg, store, "POST", "/api/picture-structure", "application/json",
                  NULL, "127.0.0.1:5050", (const uint8_t *)pjson.data, pjson.len, &resp);
    assert(resp.status == 200);
    JsonVal *ps = json_parse((const char *)resp.body, resp.body_len);
    int64_t chg_blk = 0, unc_blk = 0;
    assert(ps && json_obj_get_int(ps, "changed_blocks", &chg_blk) && chg_blk == 1);
    assert(json_obj_get_int(ps, "unchanged_blocks", &unc_blk) && unc_blk == 3);
    json_free(ps);
    http_response_free(&resp);
    buf_free(&pjson);

    /* 9. City Builder creation, single-tile quadtree update (1 changed, 255 reused), and branching */
    const char *city_req = "{\"name\":\"Test Valley\"}";
    http_dispatch(&cfg, store, "POST", "/api/cities", "application/json",
                  NULL, "127.0.0.1:5050", (const uint8_t *)city_req, strlen(city_req), &resp);
    assert(resp.status == 201);
    JsonVal *cc = json_parse((const char *)resp.body, resp.body_len);
    int64_t cfid = 0, cbid = 0, cv1 = 0, cw = 0, ch = 0;
    assert(cc && json_obj_get_int(cc, "file_id", &cfid));
    assert(json_obj_get_int(cc, "branch_id", &cbid));
    assert(json_obj_get_int(cc, "version_id", &cv1));
    assert(json_obj_get_int(cc, "width", &cw) && cw == 512);
    assert(json_obj_get_int(cc, "height", &ch) && ch == 512);
    json_free(cc);
    http_response_free(&resp);

    /* Modify exactly 1 tile (32x32) in the 512x512 city -> 1 changed, 255 reused */
    ImageRGBA cimg = {0};
    assert(img_alloc(&cimg, 512, 512));
    for (size_t i = 0; i < 512u * 512u; i++) {
        cimg.pixels[i * 4 + 0] = 0x78; cimg.pixels[i * 4 + 1] = 0xa8;
        cimg.pixels[i * 4 + 2] = 0x5a; cimg.pixels[i * 4 + 3] = 0xff;
    }
    for (int y = 0; y < 32; y++) {
        for (int x = 0; x < 32; x++) {
            uint8_t *px = cimg.pixels + ((size_t)y * 512u + (size_t)x) * 4u;
            px[0] = 0xc4; px[1] = 0x65; px[2] = 0x45; px[3] = 0xff;
        }
    }
    uint8_t *cpng = NULL;
    size_t cplen = 0;
    assert(img_encode_png(&cimg, &cpng, &cplen, &prob));
    char *cb64 = base64_encode(cpng, cplen, NULL);
    free(cpng);
    img_free(&cimg);

    Buf csave;
    buf_init(&csave);
    char chdr[160];
    snprintf(chdr, sizeof(chdr),
             "{\"branch_id\":%lld,\"base_version\":%lld,\"message\":\"Place house\",\"image\":\"data:image/png;base64,",
             (long long)cbid, (long long)cv1);
    buf_append_str(&csave, chdr);
    buf_append_str(&csave, cb64);
    buf_append_str(&csave, "\"}");
    free(cb64);

    char cver_url[64];
    snprintf(cver_url, sizeof(cver_url), "/api/files/%lld/versions", (long long)cfid);
    http_dispatch(&cfg, store, "POST", cver_url, "application/json",
                  NULL, "127.0.0.1:5050", (const uint8_t *)csave.data, csave.len, &resp);
    assert(resp.status == 201);
    JsonVal *csaved = json_parse((const char *)resp.body, resp.body_len);
    int64_t cv2 = 0;
    assert(csaved && json_obj_get_int(csaved, "version_id", &cv2));
    json_free(csaved);
    http_response_free(&resp);
    buf_free(&csave);

    char cps_req[128];
    snprintf(cps_req, sizeof(cps_req), "{\"version_id\":%lld,\"against\":%lld}", (long long)cv2, (long long)cv1);
    http_dispatch(&cfg, store, "POST", "/api/picture-structure", "application/json",
                  NULL, "127.0.0.1:5050", (const uint8_t *)cps_req, strlen(cps_req), &resp);
    assert(resp.status == 200);
    JsonVal *cps = json_parse((const char *)resp.body, resp.body_len);
    int64_t c_chg = 0, c_unc = 0;
    assert(cps && json_obj_get_int(cps, "changed_blocks", &c_chg) && c_chg == 1);
    assert(json_obj_get_int(cps, "unchanged_blocks", &c_unc) && c_unc == 255);
    json_free(cps);
    http_response_free(&resp);

    store_close(store);
}

int main(void) {
    img_system_init();
    printf("Running Chronova C backend tests:\n");
    RUN_TEST(test_sha256);
    RUN_TEST(test_base64);
    RUN_TEST(test_json_canonical);
    RUN_TEST(test_persistent_binary_tree);
    RUN_TEST(test_rope_utf8_and_avl);
    RUN_TEST(test_quadtree_and_sharing);
    RUN_TEST(test_image_png_roundtrip);
    RUN_TEST(test_http_api_workflow);
    printf("All %d C backend tests passed.\n", g_passed);
    img_system_shutdown();
    return 0;
}
