from dataclasses import FrozenInstanceError
import math
import random
import unittest

from chronova.dsa.persistent_binary_tree import (
    Node, build, collect_nodes, get, reconstruct, replace,
)


class PersistentBinaryTreeTests(unittest.TestCase):
    def test_empty_tree(self):
        self.assertIsNone(build([]))
        self.assertEqual(reconstruct(None), [])
        self.assertEqual(collect_nodes(None), set())
        for operation in (lambda: get(None, 0), lambda: replace(None, 0, "X")):
            with self.assertRaises(IndexError):
                operation()

    def test_single_leaf_and_empty_string(self):
        original = build([""])
        edited = replace(original, 0, "hello")
        self.assertEqual(reconstruct(original), [""])
        self.assertEqual(reconstruct(edited), ["hello"])
        self.assertEqual(len(collect_nodes(edited) - collect_nodes(original)), 1)

    def test_reconstruction_and_lookup_preserve_order(self):
        values = ["Hello", " ", "世界", "\n", "🙂"]
        root = build(iter(values))
        self.assertEqual(reconstruct(root), values)
        for index, value in enumerate(values):
            self.assertEqual(get(root, index), value)

    def test_exact_path_copying_and_identity_sharing(self):
        original = build(["A", "B", "C", "D"])
        edited = replace(original, 2, "X")
        self.assertEqual(reconstruct(original), ["A", "B", "C", "D"])
        self.assertEqual(reconstruct(edited), ["A", "B", "X", "D"])
        self.assertIsNot(original, edited)
        self.assertIs(original.left, edited.left)
        self.assertIs(original.right.right, edited.right.right)
        self.assertIsNot(original.right, edited.right)
        self.assertIsNot(original.right.left, edited.right.left)
        before, after = collect_nodes(original), collect_nodes(edited)
        self.assertEqual((len(before), len(after)), (7, 7))
        self.assertEqual(len(after - before), 3)
        self.assertEqual(len(before & after), 4)
        self.assertEqual(len(before | after), 10)

    def test_identical_edit_reuses_entire_root(self):
        original = build(["A", "B", "C", "D"])
        for index, value in enumerate(reconstruct(original)):
            self.assertIs(replace(original, index, value), original)

    def test_branches_from_historical_root_are_independent(self):
        original = build(["A", "B", "C", "D"])
        main = replace(original, 2, "X")
        alternate = replace(original, 0, "Z")
        main_later = replace(main, 2, "Y")
        self.assertEqual(reconstruct(original), ["A", "B", "C", "D"])
        self.assertEqual(reconstruct(main), ["A", "B", "X", "D"])
        self.assertEqual(reconstruct(alternate), ["Z", "B", "C", "D"])
        self.assertEqual(reconstruct(main_later), ["A", "B", "Y", "D"])
        self.assertIs(original.right, alternate.right)

    def test_nodes_and_payloads_are_immutable(self):
        leaf = Node(value="A")
        branch = Node(left=leaf, right=Node(value="B"))
        for node, attribute, value in (
            (leaf, "value", "X"), (branch, "left", Node(value="C")),
            (branch, "size", 999),
        ):
            with self.assertRaises(FrozenInstanceError):
                setattr(node, attribute, value)
        with self.assertRaises(TypeError):
            Node(value=["mutable"])

    def test_invalid_nodes_and_inputs(self):
        with self.assertRaises(TypeError):
            Node()
        with self.assertRaises(ValueError):
            Node(left=Node(value="A"))
        with self.assertRaises(ValueError):
            Node(value="invalid", left=Node(value="A"), right=Node(value="B"))
        with self.assertRaises(TypeError):
            build(["A", 12])
        root = build(["A", "B"])
        for index in (-1, 2, 100):
            with self.assertRaises(IndexError):
                get(root, index)
            with self.assertRaises(IndexError):
                replace(root, index, "X")
        with self.assertRaises(TypeError):
            get(root, 0.5)
        with self.assertRaises(TypeError):
            replace(root, 0, ["mutable"])

    def test_non_power_of_two_sizes_are_balanced(self):
        def check(node):
            if node.is_leaf:
                self.assertEqual(node.size, 1)
                return 0
            left_height, right_height = check(node.left), check(node.right)
            self.assertLessEqual(abs(left_height - right_height), 1)
            self.assertEqual(node.size, node.left.size + node.right.size)
            return 1 + max(left_height, right_height)

        for count in (1, 2, 3, 5, 7, 9, 31, 100, 1025):
            with self.subTest(count=count):
                values = [str(index) for index in range(count)]
                root = build(values)
                height = check(root)
                self.assertEqual(height, math.ceil(math.log2(count)))
                for index in (0, count // 2, count - 1):
                    edited = replace(root, index, "changed")
                    expected = values.copy()
                    expected[index] = "changed"
                    self.assertEqual(reconstruct(edited), expected)
                    self.assertEqual(reconstruct(root), values)
                    self.assertEqual(check(edited), height)
                    self.assertLessEqual(
                        len(collect_nodes(edited) - collect_nodes(root)), height + 1,
                    )

    def test_random_historical_edits_match_independent_list_snapshots(self):
        generator = random.Random(42)
        snapshots = [[str(index) for index in range(17)]]
        roots = [build(snapshots[0])]
        for step in range(150):
            parent = generator.randrange(len(roots))
            index = generator.randrange(17)
            value = f"edit-{step}"
            expected = snapshots[parent].copy()
            expected[index] = value
            roots.append(replace(roots[parent], index, value))
            snapshots.append(expected)
        # Full copies are a test oracle only, never our implementation's history.
        for root, expected in zip(roots, snapshots):
            self.assertEqual(reconstruct(root), expected)


if __name__ == "__main__":
    unittest.main()
