"""Run from the repository root: python3 -m examples.persistent_tree_demo."""

from chronova.dsa.persistent_binary_tree import (
    Node, build, collect_nodes, reconstruct, replace,
)


def main() -> None:
    original = build(["A", "B", "C", "D"])
    assert original is not None
    edited = replace(original, 2, "X")
    alternate = replace(original, 0, "Z")
    before = collect_nodes(original)
    after = collect_nodes(edited)
    labels: dict[Node, str] = {}

    def draw(node: Node, previous: set[Node] | None, indent: str = "") -> None:
        # Labels identify object references in this run, not stored SHA-256 IDs.
        if node not in labels:
            labels[node] = f"N{len(labels) + 1:02d}"
        status = "" if previous is None else ("reused" if node in previous else "new")
        content = repr(node.value) if node.is_leaf else f"branch, {node.size} leaves"
        print(f"{indent}{labels[node]} {content} {status}".rstrip())
        if not node.is_leaf:
            assert node.left is not None and node.right is not None
            draw(node.left, previous, indent + "  ")
            draw(node.right, previous, indent + "  ")

    print("Chronova / Phase 2: persistent binary tree")
    print("\nVersion 1")
    draw(original, None)
    print("\nVersion 2: replace leaf index 2 with 'X'")
    draw(edited, before)
    print(f"\nVersion 1 reconstructed: {reconstruct(original)}")
    print(f"Version 2 reconstructed: {reconstruct(edited)}")
    print(f"Alternate from version 1: {reconstruct(alternate)}")
    print(f"\nNodes in version 1: {len(before)}")
    print(f"Nodes in version 2: {len(after)}")
    print(f"New nodes for version 2: {len(after - before)}")
    print(f"Reused nodes in version 2: {len(after & before)}")
    print(f"Unique nodes across versions 1 and 2: {len(before | after)}")
    print(f"Left subtree is the same object: {original.left is edited.left}")
    print(f"Identical edit returns the same root: {replace(edited, 2, 'X') is edited}")
    print("\nCounts measure Python node objects, not bytes or database storage.")


if __name__ == "__main__":
    main()
