#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "http_server.h"
#include "image.h"
#include "workspace.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool file_exists(const char *path) {
#ifdef _WIN32
    DWORD attrs = GetFileAttributesA(path);
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
#else
    struct stat st;
    return stat(path, &st) == 0 && !S_ISDIR(st.st_mode);
#endif
}

static bool resolve_abs_path(const char *src, char out[1024]) {
#ifdef _WIN32
    return _fullpath(out, src, 1024) != NULL;
#else
    char tmp[PATH_MAX];
    if (realpath(src, tmp) != NULL) {
        snprintf(out, 1024, "%s", tmp);
        return true;
    }
    return false;
#endif
}

static bool detect_root(const char *explicit_root, char out_root[1024]) {
    if (explicit_root && explicit_root[0]) {
        snprintf(out_root, 1024, "%s", explicit_root);
        return true;
    }
    const char *candidates[] = { ".", "..", "../.." };
    char probe[1024];
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        snprintf(probe, sizeof(probe), "%s/templates/workspace.html", candidates[i]);
        if (file_exists(probe)) {
            if (!resolve_abs_path(candidates[i], out_root)) {
                snprintf(out_root, 1024, "%s", candidates[i]);
            }
            return true;
        }
    }
    if (!resolve_abs_path(".", out_root)) snprintf(out_root, 1024, ".");
    return false;
}

int main(int argc, char **argv) {
    ServerConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.port = 5050;
    const char *env_port = getenv("PORT");
    if (env_port && atoi(env_port) > 0) {
        cfg.port = atoi(env_port);
        cfg.bind_any = true;
    }

    const char *explicit_root = NULL;
    const char *explicit_db = NULL;
    bool no_seed = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            cfg.port = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--host") == 0 && i + 1 < argc) {
            const char *h = argv[++i];
            cfg.bind_any = (strcmp(h, "0.0.0.0") == 0 || strcmp(h, "*") == 0);
        } else if (strcmp(argv[i], "--root") == 0 && i + 1 < argc) {
            explicit_root = argv[++i];
        } else if (strcmp(argv[i], "--db") == 0 && i + 1 < argc) {
            explicit_db = argv[++i];
        } else if (strcmp(argv[i], "--no-seed") == 0) {
            no_seed = true;
        }
    }

    if (!detect_root(explicit_root, cfg.root_dir)) {
        fprintf(stderr, "Warning: templates/workspace.html not found; pass --root <Chronova_dir>.\n");
    }
    if (explicit_db) {
        snprintf(cfg.db_path, sizeof(cfg.db_path), "%s", explicit_db);
    } else {
        snprintf(cfg.db_path, sizeof(cfg.db_path), "%s/instance/chronova.sqlite3", cfg.root_dir);
    }
    snprintf(cfg.static_dir, sizeof(cfg.static_dir), "%s/static", cfg.root_dir);
    snprintf(cfg.template_path, sizeof(cfg.template_path), "%s/templates/workspace.html", cfg.root_dir);
    snprintf(cfg.demo_dir, sizeof(cfg.demo_dir), "%s/static/demo-photos", cfg.root_dir);

    const char *web_candidates[] = {
        "c_backend/web",
        "chronova/c_backend/web",
        "web",
        "../chronova/c_backend/web"
    };
    char web_probe[1088];
    for (size_t i = 0; i < sizeof(web_candidates) / sizeof(web_candidates[0]); i++) {
        snprintf(web_probe, sizeof(web_probe), "%s/workspace.html", web_candidates[i]);
        if (file_exists(web_probe)) {
            if (!resolve_abs_path(web_candidates[i], cfg.web_dir)) {
                snprintf(cfg.web_dir, sizeof(cfg.web_dir), "%s", web_candidates[i]);
            }
            break;
        }
    }
    if (!cfg.web_dir[0]) {
        snprintf(web_probe, sizeof(web_probe), "%s/chronova/c_backend/web/workspace.html", cfg.root_dir);
        if (file_exists(web_probe)) {
            snprintf(cfg.web_dir, sizeof(cfg.web_dir), "%s/chronova/c_backend/web", cfg.root_dir);
        }
    }
    if (!cfg.web_dir[0]) {
        char exe_path[1024] = {0};
#ifdef _WIN32
        bool got_exe = GetModuleFileNameA(NULL, exe_path, sizeof(exe_path) - 1) > 0;
#else
        ssize_t rlen = readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1);
        bool got_exe = rlen > 0;
        if (got_exe) exe_path[rlen] = '\0';
#endif
        if (got_exe) {
            char *slash = strrchr(exe_path, '\\');
            if (!slash) slash = strrchr(exe_path, '/');
            if (slash) {
                *slash = '\0';
                snprintf(web_probe, sizeof(web_probe), "%s/web/workspace.html", exe_path);
                if (file_exists(web_probe)) {
                    snprintf(cfg.web_dir, sizeof(cfg.web_dir), "%s/web", exe_path);
                }
            }
        }
    }

    if (!img_system_init()) {
        fprintf(stderr, "Failed to initialize Windows Imaging Component (COM).\n");
        return 1;
    }

    Problem prob;
    problem_clear(&prob);
    Store *store = store_open(cfg.db_path, &prob);
    if (!store) {
        fprintf(stderr, "Database error: %s\n", prob.message);
        img_system_shutdown();
        return 1;
    }
    if (!no_seed) {
        Workspace ws;
        ws_init(&ws, store);
        if (!ws_seed_demo(&ws, cfg.demo_dir, &prob)) {
            fprintf(stderr, "Demo seeding warning: %s\n", prob.message);
        }
    }
    store_close(store);

    int rc = http_serve(&cfg);
    img_system_shutdown();
    return rc;
}
