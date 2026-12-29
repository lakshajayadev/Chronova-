$ErrorActionPreference = 'Stop'
Push-Location $PSScriptRoot
try {
    if (-not (Test-Path "vendor/sqlite3.c")) {
        throw "vendor/sqlite3.c not found."
    }
    New-Item -ItemType Directory -Force -Path build | Out-Null

    if (-not (Test-Path "build/sqlite3.o") -or ((Get-Item "vendor/sqlite3.c").LastWriteTime -gt (Get-Item "build/sqlite3.o").LastWriteTime)) {
        Write-Host "Compiling SQLite3 amalgamation..."
        gcc -O2 -Ivendor -DSQLITE_THREADSAFE=1 -c vendor/sqlite3.c -o build/sqlite3.o
    }

    $coreSrcs = @(
        "src/sha256.c",
        "src/base64.c",
        "src/json.c",
        "src/image.c",
        "src/persistent_tree.c",
        "src/store.c",
        "src/rope.c",
        "src/quadtree.c",
        "src/workspace.c",
        "src/http_server.c"
    )

    $objs = @("build/sqlite3.o")
    foreach ($s in $coreSrcs) {
        $obj = "build/" + [System.IO.Path]::GetFileNameWithoutExtension($s) + ".o"
        gcc -O2 -Wall -Wextra -Isrc -Ivendor -c $s -o $obj
        if ($LASTEXITCODE -ne 0) { throw "Failed compiling $s" }
        $objs += $obj
    }

    gcc -O2 -Wall -Wextra -Isrc -Ivendor -c src/main.c -o build/main.o
    if ($LASTEXITCODE -ne 0) { throw "Failed compiling src/main.c" }
    gcc -O2 -Wall -Wextra -o chronova_server.exe @($objs + "build/main.o") -lws2_32 -lole32 -lwindowscodecs -luuid
    if ($LASTEXITCODE -ne 0) { throw "Failed linking chronova_server.exe (is it currently running? Stop it with Ctrl+C and rerun build.ps1)" }
    Write-Host "Built chronova_server.exe successfully."

    if (Test-Path "tests/test_c_backend.c") {
        gcc -O2 -Wall -Wextra -Isrc -Ivendor @($objs + "tests/test_c_backend.c") -o build/test_c_backend.exe -lws2_32 -lole32 -lwindowscodecs -luuid
        if ($LASTEXITCODE -ne 0) { throw "Failed linking build/test_c_backend.exe" }
        Write-Host "Built build/test_c_backend.exe successfully."
    }
} finally {
    Pop-Location
}
