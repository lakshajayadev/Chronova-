import random
import tempfile
import unittest
from pathlib import Path

import numpy as np

from chronova.dsa.rope import Rope
from chronova.dsa.quadtree import Quadtree
from chronova.storage.repository import Store


class EngineTests(unittest.TestCase):
    def setUp(self):
        self.store = Store()
        self.rope = Rope(self.store)
        self.quad = Quadtree(self.store)

    def tearDown(self):
        self.store.close()

    def check_rope(self, root):
        if root is None:
            return 0, 0
        node = self.store.node(root)
        if "chunk" in node:
            text = self.store.chunk(node["chunk"]).decode()
            self.assertEqual(len(text), node["length"])
            self.assertEqual(node["height"], 1)
            self.assertLessEqual(len(text), self.rope.CHUNK_SIZE)
            return node["length"], 1
        al, ah = self.check_rope(node["children"][0])
        bl, bh = self.check_rope(node["children"][1])
        self.assertLessEqual(abs(ah - bh), 1)
        self.assertEqual(node["height"], 1 + max(ah, bh))
        self.assertEqual(node["length"], al + bl)
        return al + bl, node["height"]

    def test_rope_split_insert_delete_replace_unicode(self):
        text = "α🙂\n" * 300
        root = self.rope.build(text)
        for position in (0, 1, 191, 192, 193, 500, len(text)):
            left, right = self.rope.split(root, position)
            self.assertEqual(self.rope.reconstruct(left), text[:position])
            self.assertEqual(self.rope.reconstruct(right), text[position:])
            self.check_rope(left)
            self.check_rope(right)
        inserted = self.rope.insert(root, 200, "new text")
        self.assertEqual(self.rope.reconstruct(inserted), text[:200] + "new text" + text[200:])
        deleted = self.rope.delete(inserted, 200, 208)
        self.assertEqual(self.rope.reconstruct(deleted), text)
        self.assertIsNone(self.rope.delete(root, 0, len(text)))
        self.assertEqual(self.rope.reconstruct(root), text)
        self.assertEqual(self.rope.update(root, text), root)
        for start, end in ((-1, 2), (3, 2), (0, len(text) + 1)):
            with self.assertRaises(IndexError):
                self.rope.replace(root, start, end, "x")

    def test_random_rope_edits_preserve_history_and_balance(self):
        rng = random.Random(7)
        snapshots = ["start🙂" * 150]
        roots = [self.rope.build(snapshots[0])]
        for _ in range(180):
            parent = rng.randrange(len(roots))
            old = snapshots[parent]
            a, b = sorted((rng.randrange(len(old) + 1), rng.randrange(len(old) + 1)))
            addition = "abc🙂\n" * rng.randrange(60)
            expected = old[:a] + addition + old[b:]
            root = self.rope.replace(roots[parent], a, b, addition)
            self.assertEqual(self.rope.reconstruct(root), expected)
            self.check_rope(root)
            roots.append(root)
            snapshots.append(expected)
        for root, snapshot in zip(roots, snapshots):
            self.assertEqual(self.rope.reconstruct(root), snapshot)

    def test_many_end_insertions_remain_balanced(self):
        root = None
        for index in range(300):
            root = self.rope.insert(root, self.rope.length(root), str(index % 10))
            self.check_rope(root)
        self.assertEqual(self.rope.reconstruct(root), "0123456789" * 30)

    def test_full_draft_updates_share_chunks_and_handle_empty(self):
        text = "".join(chr(65 + i) * 192 for i in range(10))
        original = self.rope.build(text)
        updated = self.rope.update(original, text[:700] + "NEW" + text[703:])
        old_nodes, old_chunks = self.store.reachable(original)
        new_nodes, new_chunks = self.store.reachable(updated)
        self.assertTrue(old_nodes & new_nodes)
        self.assertGreaterEqual(len(old_chunks & new_chunks), 9)
        self.assertEqual(self.rope.reconstruct(original), text)
        self.assertIsNone(self.rope.update(original, ""))
        self.assertEqual(self.rope.reconstruct(self.rope.update(None, "🙂")), "🙂")

    def test_quadtree_odd_narrow_and_non_square_images(self):
        rng = np.random.default_rng(123)
        for height, width in ((1, 1), (1, 97), (97, 1), (35, 67), (127, 131)):
            pixels = rng.integers(0, 256, size=(height, width, 4), dtype=np.uint8)
            root = self.quad.build(pixels)
            np.testing.assert_array_equal(self.quad.reconstruct(root), pixels)
            self.assertEqual(self.quad.build(pixels, root), root)
        with self.assertRaises(ValueError):
            self.quad.build(np.zeros((0, 2, 4), dtype=np.uint8))

    def test_local_global_repeated_image_changes_and_deduplication(self):
        pixels = np.random.default_rng(9).integers(0, 240, (128, 128, 4), dtype=np.uint8)
        original = self.quad.build(pixels)
        local = pixels.copy()
        local[3, 4] = [255, 255, 255, 255]
        updated = self.quad.build(local, original)
        old_nodes, old_chunks = self.store.reachable(original)
        new_nodes, new_chunks = self.store.reachable(updated)
        self.assertEqual(len(new_nodes - old_nodes), 3)
        self.assertEqual(len(new_chunks - old_chunks), 1)
        self.assertEqual(len(old_chunks & new_chunks), 15)
        np.testing.assert_array_equal(self.quad.reconstruct(original), pixels)
        np.testing.assert_array_equal(self.quad.reconstruct(updated), local)
        again = local.copy()
        again[3, 4] = [1, 2, 3, 4]
        newest = self.quad.build(again, updated)
        np.testing.assert_array_equal(self.quad.reconstruct(newest), again)
        global_change = self.quad.build(pixels + np.uint8(1), original)
        self.assertFalse(old_chunks & self.store.reachable(global_change)[1])
        self.assertEqual(self.quad.build(pixels, updated), original)

    def test_node_store_does_not_expose_mutable_cached_state(self):
        root = self.rope.build("hello" * 100)
        changed = self.store.node(root)
        changed["children"].clear()
        self.assertEqual(self.rope.reconstruct(root), "hello" * 100)

    def test_durable_roots_and_integrity_verification(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "data.sqlite3"
            store = Store(path)
            text_root = Rope(store).build("persist 🙂\n" * 100)
            pixels = np.full((37, 81, 4), 127, dtype=np.uint8)
            image_root = Quadtree(store).build(pixels)
            store.db.commit()
            store.close()
            reopened = Store(path)
            self.assertEqual(Rope(reopened).reconstruct(text_root), "persist 🙂\n" * 100)
            np.testing.assert_array_equal(Quadtree(reopened).reconstruct(image_root), pixels)
            key = reopened.node(image_root)["children"][0]
            reopened.close()
            corrupt = Store(path)
            corrupt.db.execute("UPDATE nodes SET data='{}' WHERE id=?", (key,))
            corrupt.db.commit()
            with self.assertRaisesRegex(ValueError, "integrity"):
                corrupt.node(key)
            corrupt.close()
