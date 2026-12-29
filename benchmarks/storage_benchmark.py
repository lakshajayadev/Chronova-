"""Run: python3 -m benchmarks.storage_benchmark

Measures logical records using the application's analytics implementation.
Temporary SQLite databases are removed on exit; user's files are never changed.
"""
import json
from pathlib import Path
import tempfile
from time import perf_counter

import numpy as np

from chronova.services.workspace import Workspace, png_bytes
from chronova.storage.repository import Store


def measure(name, kind, original, mutate, edits=8):
    with tempfile.TemporaryDirectory() as folder:
        store = Store(Path(folder) / "benchmark.sqlite3")
        workspace = Workspace(store)
        size = len(original.encode()) if kind == "text" else len(png_bytes(original))
        started = perf_counter()
        first = workspace.create(name, kind, original, size)
        version = first["version_id"]
        value = original
        for index in range(edits):
            value = mutate(value, index)
            version = workspace.save(first["file_id"], first["branch_id"], version,
                                     value, "Benchmark edit " + str(index + 1))["version_id"]
        elapsed = perf_counter() - started
        result = workspace.analytics(first["file_id"])
        record = {key: result[key] for key in ("versions", "unique_chunks", "shared_chunks",
                  "nodes", "chunk_bytes", "overhead", "actual", "full_copy")}
        record.update(scenario=name, saved_percent=round(result["saved_percent"], 2),
                      build_and_save_seconds=round(elapsed, 4))
        store.close()
        return record


def main():
    text = "".join("Observation %04d: preserve this part of the historical record.\n" % i
                   for i in range(700))
    pixels = np.random.default_rng(2026).integers(0, 256, (256, 256, 4), dtype=np.uint8)
    pixels[:, :, 3] = 255

    def local_image(previous, index):
        result = previous.copy()
        result[8 + index:12 + index, 10:14, :3] = [90 + index, 120, 70]
        return result

    def global_image(previous, _index):
        result = previous.copy()
        result[:, :, :3] = (result[:, :, :3].astype(np.uint16) + 1) % 256
        return result

    results = [
        measure("text-localized", "text", text,
                lambda value, i: value[:500 + i] + chr(65 + i) + value[501 + i:]),
        measure("image-localized", "image", pixels, local_image),
        measure("image-global", "image", pixels, global_image),
        measure("tiny-text-overhead", "text", "hello", lambda value, i: value + str(i)),
    ]
    print(json.dumps({"measurement": "Logical bytes, including tree/ID/metadata overhead; "
                      "full copies use the same UTF-8/RGBA representation and metadata. "
                      "Timing is machine-dependent and includes the full-history pruning sweep.",
                      "results": results}, indent=2))


if __name__ == "__main__":
    main()
