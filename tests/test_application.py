from io import BytesIO
import tempfile
import unittest
from pathlib import Path

import numpy as np

from app import create_app
from chronova.services.workspace import png_bytes
from chronova.storage.repository import Store, canonical


class ApplicationTests(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.path = Path(self.folder.name) / "test.sqlite3"
        self.app = create_app(self.path, seed=False)
        self.app.testing = True
        self.client = self.app.test_client()

    def tearDown(self):
        self.folder.cleanup()

    def upload(self, text="hello\nworld\n", name="notes.md"):
        payload = text.encode() if isinstance(text, str) else text
        response = self.client.post("/api/files", data={"file": (BytesIO(payload), name)})
        self.assertEqual(response.status_code, 201, response.json)
        result = response.json
        response.request.environ["wsgi.input"].close()
        response.close()
        return result

    def test_save_branch_switch_restore_and_restart(self):
        first = self.upload()
        file_id, branch_id, v1 = first["file_id"], first["branch_id"], first["version_id"]
        saved = self.client.post(f"/api/files/{file_id}/versions", json={
            "branch_id": branch_id, "base_version": v1, "text": "hello\nfuture\n", "message": "Edit"})
        self.assertEqual(saved.status_code, 201)
        v2 = saved.json["version_id"]
        alternate = self.client.post(f"/api/files/{file_id}/branches", json={"version_id": v1, "name": "alternate"})
        self.assertEqual(alternate.status_code, 201)
        alternate_id = alternate.json["branch_id"]
        v3 = self.client.post(f"/api/files/{file_id}/versions", json={
            "branch_id": alternate_id, "base_version": v1, "text": "different future"}).json["version_id"]
        stale = self.client.post(f"/api/files/{file_id}/versions", json={
            "branch_id": branch_id, "base_version": v1, "text": "stale"})
        self.assertEqual(stale.status_code, 409)
        restored = self.client.post(f"/api/files/{file_id}/restore", json={
            "branch_id": branch_id, "version_id": v1, "expected_head": v2})
        self.assertEqual(restored.status_code, 201)
        v4 = restored.json["version_id"]
        self.assertEqual(self.client.get(f"/api/versions/{v4}").json["parent_id"], v2)
        roots = [self.client.get(f"/api/versions/{v}").json["root"] for v in (v1, v4)]
        self.assertEqual(roots[0], roots[1])
        restarted = create_app(self.path, seed=False).test_client()
        for version, text in ((v1, "hello\nworld\n"), (v2, "hello\nfuture\n"), (v3, "different future"), (v4, "hello\nworld\n")):
            self.assertEqual(restarted.get(f"/api/versions/{version}/content").data.decode(), text)
        details = restarted.get(f"/api/files/{file_id}").json
        self.assertEqual([b["head"] for b in details["branches"]], [v4, v3])
        listing = restarted.get("/api/files").json["files"]
        self.assertEqual(listing[0]["head"], v4)  # Thumbnail follows main, not another branch.
        duplicate = self.client.post(f"/api/files/{file_id}/branches", json={"version_id": v1, "name": "main"})
        self.assertEqual(duplicate.status_code, 409)

    def test_storage_accounting_matches_records_and_has_no_orphans(self):
        first = self.upload("a" * 1000)
        file_id = first["file_id"]
        self.client.post(f"/api/files/{file_id}/versions", json={
            "branch_id": first["branch_id"], "base_version": first["version_id"], "text": "a" * 999 + "b"})
        analytics = self.client.get(f"/api/files/{file_id}/analytics").json
        store = Store(self.path)
        details = self.client.get(f"/api/files/{file_id}").json
        nodes, chunks = set(), set()
        for version in details["versions"]:
            n, c = store.reachable(version["root"])
            nodes.update(n)
            chunks.update(c)
        self.assertEqual(store.db.execute("SELECT COUNT(*) FROM nodes").fetchone()[0], len(nodes))
        self.assertEqual(store.db.execute("SELECT COUNT(*) FROM chunks").fetchone()[0], len(chunks))
        payload = sum(len(store.chunk(c)) for c in chunks)
        node_bytes = sum(64 + len(canonical(store.node(n)).encode()) for n in nodes)
        self.assertEqual(analytics["actual"], payload + 64 * len(chunks) + node_bytes + analytics["metadata_bytes"])
        self.assertEqual(analytics["full_copy"], 2000 + analytics["metadata_bytes"])
        self.assertEqual(analytics["series"][-1]["persistent"], analytics["actual"])
        self.assertGreater(analytics["shared_chunks"], 0)
        store.close()

    def test_text_diff_and_newline_only_difference(self):
        first = self.upload("one\ntwo\n")
        second = self.client.post(f"/api/files/{first['file_id']}/versions", json={
            "branch_id": first["branch_id"], "base_version": first["version_id"], "text": "one\nthree\n"}).json["version_id"]
        diff = self.client.get(f"/api/compare?a={first['version_id']}&b={second}").json
        self.assertEqual((diff["added"], diff["deleted"], diff["changed"]), (1, 1, 1))
        third = self.client.post(f"/api/files/{first['file_id']}/versions", json={
            "branch_id": first["branch_id"], "base_version": second, "text": "one\nthree"}).json["version_id"]
        self.assertTrue(self.client.get(f"/api/compare?a={second}&b={third}").json["newline_only"])

    def test_image_save_download_compare_and_changed_dimensions(self):
        import base64
        pixels = np.full((35, 67, 4), 255, dtype=np.uint8)
        first = self.upload(png_bytes(pixels), "odd.png")
        changed = pixels[:30, :60].copy()
        changed[0, 0] = [0, 0, 0, 255]
        encoded = "data:image/png;base64," + base64.b64encode(png_bytes(changed)).decode()
        second = self.client.post(f"/api/files/{first['file_id']}/versions", json={
            "branch_id": first["branch_id"], "base_version": first["version_id"], "image": encoded})
        self.assertEqual(second.status_code, 201, second.json)
        diff = self.client.get(f"/api/compare?a={first['version_id']}&b={second.json['version_id']}").json
        self.assertEqual(diff["changed_pixels"], 35 * 67 - 30 * 60 + 1)
        self.assertEqual(diff["left_size"], [67, 35])
        self.assertEqual(diff["right_size"], [60, 30])
        content = self.client.get(f"/api/versions/{first['version_id']}/content?download=1")
        self.assertEqual(content.mimetype, "image/png")
        self.assertIn("attachment", content.headers["Content-Disposition"])
        tree = self.client.get(f"/api/versions/{second.json['version_id']}/tree?depth=0").json
        self.assertEqual(len(tree["nodes"]), 1)
        self.assertTrue(tree["nodes"][0]["collapsed"])
        node = self.client.get("/api/nodes/" + tree["nodes"][0]["id"])
        self.assertEqual(node.status_code, 200)

    def test_invalid_uploads_empty_files_and_cross_file_checks(self):
        empty = self.upload("")
        self.assertEqual(self.client.get(f"/api/versions/{empty['version_id']}").json["text"], "")
        for payload, name in ((b"fake", "bad.png"), (b"\xff", "bad.txt"), (b"a\x00b", "bad.py"), (b"x", "bad.exe"), (b"x" * (512 * 1024 + 1), "large.txt")):
            response = self.client.post("/api/files", data={"file": (BytesIO(payload), name)})
            self.assertEqual(response.status_code, 400, response.json)
            # Werkzeug's test multipart encoder spools this large request body.
            # Close its input stream explicitly; it is owned by the test client.
            response.request.environ["wsgi.input"].close()
            response.close()
        second = self.upload("other")
        response = self.client.post(f"/api/files/{empty['file_id']}/branches", json={"version_id": second["version_id"], "name": "bad"})
        self.assertEqual(response.status_code, 400)
        response = self.client.get(f"/api/compare?a={empty['version_id']}&b={second['version_id']}")
        self.assertEqual(response.status_code, 400)
        response = self.client.post("/api/files", headers={"Origin": "https://example.com"})
        self.assertEqual(response.status_code, 403)
        response = self.client.post(f"/api/files/{empty['file_id']}/versions", json=[])
        self.assertEqual(response.status_code, 400)

    def test_seeded_demo_uses_real_storage_and_is_idempotent(self):
        demo = create_app(self.path, seed=True).test_client()
        self.assertEqual(len(demo.get("/api/files").json["files"]), 3)
        create_app(self.path, seed=True)
        self.assertEqual(len(demo.get("/api/files").json["files"]), 3)
        for file in demo.get("/api/files").json["files"]:
            self.assertIsNotNone(file["demo"])
            self.assertEqual(file["version_count"], 2)
            details = demo.get(f"/api/files/{file['id']}").json
            for version in details["versions"]:
                self.assertEqual(demo.get(f"/api/versions/{version['id']}/content").status_code, 200)

    def test_workspace_and_every_frontend_asset_are_served(self):
        response = self.client.get("/")
        self.assertEqual(response.status_code, 200)
        self.assertIn(b"<title>Chronova", response.data)
        scripts = ["text_io.js", "image_editor.js", "tree_view.js", "workspace.js"]
        positions = [response.data.index(("/static/js/" + name).encode()) for name in scripts]
        self.assertEqual(positions, sorted(positions))
        for asset in ["css/workspace.css"] + ["js/" + name for name in scripts]:
            response = self.client.get("/static/" + asset)
            self.assertEqual(response.status_code, 200, asset)
            response.close()

    def test_jpeg_upload_preserves_its_initial_decoded_pixels(self):
        from PIL import Image
        output = BytesIO()
        source = np.random.default_rng(42).integers(0, 256, (31, 47, 3), dtype=np.uint8)
        Image.fromarray(source).save(output, format="JPEG")
        payload = output.getvalue()
        with Image.open(BytesIO(payload)) as decoded:
            expected = np.array(decoded.convert("RGBA"))
        first = self.upload(payload, "photo.jpeg")
        response = self.client.get(f"/api/versions/{first['version_id']}/content")
        with Image.open(BytesIO(response.data)) as restored:
            np.testing.assert_array_equal(np.array(restored), expected)
        response.close()

    def test_small_files_report_overhead_instead_of_fake_savings(self):
        first = self.upload("hello")
        result = self.client.get(f"/api/files/{first['file_id']}/analytics").json
        self.assertLess(result["saved_percent"], 0)
        self.assertGreater(result["actual"], result["full_copy"])

    def test_image_and_text_documented_upload_limits(self):
        wide = np.zeros((1, 10001, 4), dtype=np.uint8)
        response = self.client.post("/api/files", data={"file": (BytesIO(png_bytes(wide)), "wide.png")})
        self.assertEqual(response.status_code, 400)
        self.assertIn("10,000", response.json["error"])
        large = np.zeros((1415, 1415, 4), dtype=np.uint8)
        response = self.client.post("/api/files", data={"file": (BytesIO(png_bytes(large)), "large.png")})
        self.assertEqual(response.status_code, 201)
        self.assertLessEqual(response.json["width"] * response.json["height"], 2_000_000)
        boundary = self.upload("a" * (512 * 1024), "boundary.txt")
        restored = self.client.get(f"/api/versions/{boundary['version_id']}/content")
        self.assertEqual(len(restored.data), 512 * 1024)
        restored.close()

    def test_draft_comparison_and_tree_do_not_write_history(self):
        import base64
        pixels = np.random.default_rng(75).integers(0, 256, (128, 128, 4), dtype=np.uint8)
        first = self.upload(png_bytes(pixels), "test-photo.png")
        changed = pixels.copy()
        changed[5, 5] = [1, 2, 3, 255]
        encoded = "data:image/png;base64," + base64.b64encode(png_bytes(changed)).decode()
        store = Store(self.path)
        def counts():
            return tuple(store.db.execute("SELECT COUNT(*) FROM " + table).fetchone()[0]
                         for table in ("nodes", "chunks", "versions", "branches"))
        before = counts()
        response = self.client.post("/api/picture-structure", json={
            "version_id": first["version_id"], "against": first["version_id"], "image": encoded})
        self.assertEqual(response.status_code, 200, response.json)
        preview = response.json
        self.assertTrue(preview["draft"])
        self.assertEqual((preview["changed_blocks"], preview["unchanged_blocks"]), (1, 15))
        self.assertEqual(preview["new_nodes"], 3)
        self.assertEqual(sum(part["changed"] for part in preview["parts"]), 1)
        self.assertEqual(preview["parts"][0]["label"], "Top left")
        diff = self.client.post("/api/compare-preview", json={"version_id": first["version_id"], "image": encoded})
        self.assertEqual(diff.status_code, 200, diff.json)
        self.assertEqual(diff.json["changed_pixels"], 1)
        self.assertEqual(counts(), before)
        saved = self.client.post(f"/api/files/{first['file_id']}/versions", json={
            "branch_id": first["branch_id"], "base_version": first["version_id"], "image": encoded})
        self.assertEqual(saved.status_code, 201, saved.json)
        version = self.client.get(f"/api/versions/{saved.json['version_id']}").json
        self.assertEqual(version["root"], preview["root"])  # Actual preview and durable engine agree.
        store.close()

    def test_small_photo_preview_has_no_fabricated_child_nodes(self):
        pixels = np.full((8, 9, 4), 255, dtype=np.uint8)
        first = self.upload(png_bytes(pixels), "tiny.png")
        result = self.client.post("/api/picture-structure", json={
            "version_id": first["version_id"], "against": first["version_id"]})
        self.assertEqual(result.status_code, 200)
        self.assertEqual(result.json["parts"], [])
        self.assertEqual(result.json["unchanged_blocks"], 1)
        self.assertFalse(result.json["changed"])

    def test_adding_photo_demos_keeps_existing_user_files(self):
        original = self.upload("Keep my existing work", "my-notes.txt")
        upgraded = create_app(self.path, seed=True).test_client()
        self.assertEqual(len(upgraded.get("/api/files").json["files"]), 4)
        content = upgraded.get(f"/api/versions/{original['version_id']}/content")
        self.assertEqual(content.data.decode(), "Keep my existing work")
        content.close()

    def test_real_photo_orientation_and_webp_upload(self):
        from PIL import Image, ImageOps
        source = Image.new("RGB", (30, 15), "#597b45")
        exif = Image.Exif()
        exif[274] = 6
        output = BytesIO()
        source.save(output, format="JPEG", exif=exif)
        payload = output.getvalue()
        with Image.open(BytesIO(payload)) as decoded:
            expected = np.array(ImageOps.exif_transpose(decoded).convert("RGBA"))
        result = self.upload(payload, "phone.jpg")
        self.assertEqual((result["width"], result["height"]), (15, 30))
        content = self.client.get(f"/api/versions/{result['version_id']}/content")
        with Image.open(BytesIO(content.data)) as restored:
            np.testing.assert_array_equal(np.array(restored), expected)
        content.close()
        output = BytesIO()
        source.save(output, format="WEBP", lossless=True)
        result = self.upload(output.getvalue(), "camera.webp")
        self.assertEqual((result["width"], result["height"]), (30, 15))


if __name__ == "__main__":
    unittest.main()
