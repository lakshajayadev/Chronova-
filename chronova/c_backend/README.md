# Chronova C Backend

Standalone WinSock2 + SQLite3 + WIC HTTP backend replacing `app.py` and the Python `chronova` engine.

## Build (Windows / MinGW-w64)

From `chronova/c_backend`:

```powershell
.\build.ps1
```

This compiles `sqlite3.c` and all C modules (`sha256`, `base64`, `json`, `image`, `persistent_tree`, `store`, `rope`, `quadtree`, `workspace`, `http_server`, `main`) into `chronova_server.exe` and `build/test_c_backend.exe`.

## Run

Run from the parent `Chronova/` repository root (where `templates/`, `static/`, and `instance/` live), or pass `--root <path>`:

```powershell
.\chronova\c_backend\chronova_server.exe --root .
```

Options:
- `--port <N>` (or `PORT` environment variable, default `5050`)
- `--root <dir>` (auto-detects `.`, `..`, or `../..` containing `templates/workspace.html`)
- `--db <path>` (defaults to `<root>/instance/chronova.sqlite3`)
- `--no-seed` (skip demo photo seeding on startup)

Then open **http://127.0.0.1:5050**.

## Test

```powershell
.\chronova\c_backend\build\test_c_backend.exe
```
