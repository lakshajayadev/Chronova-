# Phase 2 — Persistent data structure fundamentals

## What we are building and why

We are building a small balanced binary tree whose leaves contain strings.
You can replace one leaf without changing any previous version. It isolates the
most important idea behind Chronova before we add text editing or pixels.

A normal mutable tree changes its existing nodes. Any older reference to that
tree then sees the change. Our persistent tree creates replacement nodes and
keeps the old root accessible. Think of a root as the starting point of a set of
assembly instructions: following its references reconstructs one version.

Persistence here means preserving old states in memory. Durability means keeping
data across process restarts. SQLite will provide durability in Phase 5; this
phase provides persistence only.

## Why this structure?

An array is excellent for one snapshot and direct indexing. However, making an
independent full-array snapshot per edit takes linear space. A linked list needs
a linear walk to find a position; a singly linked persistent list may also need
to copy the whole prefix before the edited element. A mutable tree gives fast
navigation but does not preserve old states. A balanced persistent tree combines
logarithmic navigation with sharing of unaffected subtrees.

This does not imply trees always use fewer bytes than arrays. Nodes and references
have overhead. We measure actual storage later.

## Files and their roles

| File | Why it exists |
| --- | --- |
| `chronova/dsa/persistent_binary_tree.py` | Algorithms with no web or database dependencies |
| `examples/persistent_tree_demo.py` | Prints real node references and reconstructed versions |
| `tests/test_persistent_binary_tree.py` | Checks correctness, sharing, balance and historical states |
| `README.md` | Run commands and honest project status |

Package `__init__.py` files let us run the example as a module from the repository
root. `.gitignore` excludes Python caches, future virtual environments and runtime
database files.

## Node anatomy

The implementation uses a frozen dataclass:

```python
@dataclass(frozen=True, slots=True, eq=False)
class Node:
    value: str | None = None
    left: "Node | None" = None
    right: "Node | None" = None
    size: int = field(init=False)
```

- A **leaf** has a string value, no children, and `size == 1`.
- A **branch** has two children, no string value, and a size equal to the sum of
  its children's sizes.
- `size` counts leaves. It does not count characters, nodes or bytes.
- `frozen=True` prevents ordinary field assignment. Strings are immutable too,
  so we do not hide a mutable list inside a frozen node.
- `slots=True` avoids a per-instance attribute dictionary.
- `eq=False` keeps object-identity equality and hashing, letting our inspection
  sets distinguish reused objects from newly allocated objects with equal data.

`__post_init__` validates these invariants and initializes derived size metadata.
Its `object.__setattr__` call is confined to construction. Our editing algorithms
never use it to alter an existing node. Frozen dataclasses protect normal program
usage; they are not a security barrier against deliberate low-level bypasses.

Python references play the conceptual role of pointers here. A parent's `left`
field refers to a child object. Reusing that reference creates no copy of the
child or its descendants.

## Building the first version

```python
root_v1 = build(["A", "B", "C", "D"])
```

`build` materializes the input once, then recursively splits index ranges in half.
We pass range boundaries rather than repeatedly slicing lists.

1. Split `[A, B, C, D]` into `[A, B]` and `[C, D]`.
2. Split each pair into individual values.
3. A range containing one value is the base case: create a leaf.
4. Return a parent referring to the two constructed child roots.

An empty input returns `None`, our representation of an empty tree. Other sizes
also work: five leaves divide into groups of two and three. The build algorithm
produces a balanced tree without requiring a power-of-two input length.

```text
             N01
           /     \
         N02     N05
        /   \   /   \
      N03  N04 N06  N07
       A    B   C    D
```

There are four leaves and three internal nodes: seven nodes in total.

## Finding a leaf

`get(root, index)` uses zero-based **leaf positions**.

At a branch, `left.size` tells us how many positions belong to the left child.
If the requested position is smaller, go left. Otherwise, subtract `left.size`
and go right. This subtraction converts a whole-tree position into a position
relative to the right subtree.

For index `2` in the four-leaf example:

```text
Root: left.size = 2; 2 is not less than 2 → right, position 2 - 2 = 0
Right branch: left.size = 1; 0 < 1       → left
Leaf: C
```

## Updating: path copying before code

To replace `C` with `X`, descend the same route. At the leaf, create `X`.
While recursion returns, create each affected parent with one replacement child
and one existing child. Return the replacement root.

```text
Version 1 root: N01             Version 2 root: N08 [new]
       /          \                    /          \
 N02 [A, B]       N05           N02 [reused]       N09 [new]
                 /   \                           /   \
              N06 C  N07 D                    N10 X  N07 D
                                              [new] [reused]
```

`N02` includes its original two children, so reusing it also reuses `N03` and
`N04`. Sharing a subtree is stronger than copying its values into new nodes.

## Reading the update code

The public entry point is:

```python
replace(root, index, value)
```

It validates the index and string value, then invokes a recursive helper. Here is
the left-side case from that helper:

```python
if position < node.left.size:
    left = copy_path(node.left, position)
    if left is node.left:
        return node
    return Node(left=left, right=node.right)
```

`copy_path` returns the root of the edited child subtree. Notice that
`right=node.right` passes the existing right-child reference directly to the new
parent. There is no assignment to the old parent.

The right-side case is symmetrical, but subtracts `node.left.size` before
descending. The recursive base case is:

```python
if node.is_leaf:
    return node if node.value == value else Node(value=value)
```

An identical replacement returns the same leaf. Each ancestor notices its child
is unchanged and returns itself too, so the root is reused for a no-op edit.

### Dry run: `replace(root_v1, 2, "X")`

| Step | Action |
| --- | --- |
| 1 | At N01, go right with local position 0 |
| 2 | At N05, go left with local position 0 |
| 3 | At N06, create N10 containing X |
| 4 | Return N09 with left N10 and existing right N07 |
| 5 | Return N08 with existing left N02 and right N09 |

New nodes: **N08, N09, N10**. Reused nodes: **N02, N03, N04, N07**.

The labels come from the example's dictionary, assigned to real node objects
when printing. They are meaningful within that execution, not stable stored IDs.

## Reconstructing old versions

```python
root_v2 = replace(root_v1, 2, "X")
reconstruct(root_v1)  # ["A", "B", "C", "D"]
reconstruct(root_v2)  # ["A", "B", "X", "D"]
```

`reconstruct` recursively visits the left child before the right child. Its leaf
base case appends the value to an output list. `None` reconstructs as `[]`.

Both roots work because we never modified anything reachable from `root_v1`.
Keeping a list of roots is sufficient to retain in-memory history; we do not
keep full content snapshots inside the implementation.

## Alternate histories and the DAG

```python
alternate = replace(root_v1, 0, "Z")
reconstruct(alternate)  # ["Z", "B", "C", "D"]
reconstruct(root_v2)    # ["A", "B", "X", "D"]
```

This demonstrates editing an old root without changing either existing version.
It is not yet named branch management or a saved version-history tree.

The roots' content trees collectively form a DAG: several parents can reference
the same immutable child. For example, both main roots reference N02. New nodes
reference already constructed children; the update algorithm never introduces
a back-reference to an ancestor.

## Inspecting real structural sharing

`collect_nodes` performs a stack-based traversal. A set records objects already
visited, making node intersections and differences reflect real sharing:

```python
before = collect_nodes(root_v1)
after = collect_nodes(root_v2)
shared = before & after
created = after - before
unique = before | after
```

For this example, `len(shared) == 4`, `len(created) == 3` and `len(unique) == 10`.
Also, `root_v1.left is root_v2.left` is `True`. Python's `is` checks whether both
references point to the exact same object.

These counts cover roots v1 and v2 only. The separately demonstrated alternate
root has additional nodes. No byte-level savings or runtime speedup is inferred
from node counts.

## Complexity and assumptions

Let `n` be the number of leaves and `h` the tree height. Trees created by `build`
have `h = O(log n)`. Replacement preserves their shape. A manually assembled
unbalanced tree has bounds in terms of its actual height instead.

| Operation | Time | Additional space |
| --- | --- | --- |
| Build | O(n) | O(n) nodes and input references; O(log n) recursion |
| Get leaf | O(h) | O(1), using a loop |
| Replace known leaf | O(h + s) | At most h + 1 new nodes and O(h) recursion |
| Identical replacement | O(h + s) | No new tree nodes; O(h) recursion |
| Reconstruct leaf list | O(n) | O(n) output references and O(h) recursion |
| Collect reachable objects | O(v + e) | O(v) visited set and traversal storage |

Here `s` is the possible cost of comparing the old and new strings. The tree
stores string references; it does not repeatedly copy all their characters.
Joining the reconstructed strings into one document adds work proportional to
the total character output. Hashing or detecting edits across a whole uploaded
document will also add costs in later phases.

For exactly `n = 2^h` leaves, one changed leaf creates exactly `h + 1` nodes.
Two independent full-tree snapshots require `2(2n - 1)` nodes; our two four-leaf
versions require `7 + 3 = 10`, rather than 14. This compares tree node counts,
not the byte costs of persistent trees against copied strings or arrays.

## Run and verify

From the repository root:

```sh
python3 -m examples.persistent_tree_demo
python3 -m unittest tests.test_persistent_binary_tree -v
```

Expected demonstration excerpt:

```text
Version 1 reconstructed: ['A', 'B', 'C', 'D']
Version 2 reconstructed: ['A', 'B', 'X', 'D']
Alternate from version 1: ['Z', 'B', 'C', 'D']
New nodes for version 2: 3
Reused nodes in version 2: 4
Unique nodes across versions 1 and 2: 10
Left subtree is the same object: True
Identical edit returns the same root: True
```

The test suite checks:

- Exact historical reconstruction and index lookup, including Unicode strings.
- Identity sharing and exact allocation counts for the four-leaf example.
- Immutability of values, child references and derived metadata.
- Empty trees, empty strings and invalid nodes, values or indices.
- Independent edits from earlier roots and repeated edits to one leaf.
- Balanced shapes for sizes up to 1,025 leaves, including uneven sizes.
- 150 reproducible edits from randomly chosen historical roots, checked against
  independent Python-list snapshots. Those snapshots exist only as a test oracle.

Successful output ends with `Ran 10 tests` and `OK`; runtime varies. The complete
suite is the regression check for this phase. No frontend or previous engine
exists yet to test.

## Limitations and connection to the next phases

- The API replaces existing whole leaves. It does not insert or delete text.
- Balance is established during build and retained because leaf counts do not
  change. Phase 3 adds split/join operations and balancing for rope edits.
- Equal strings in separately built leaves are not globally deduplicated. No-op
  replacement is reused, but changing back to an older value can create new nodes.
  SHA-256 content identification and permanent deduplication arrive in Phase 5.
- Root references, labels and histories exist only in this Python process.
  There are no durable IDs, timestamps, branch names or database transactions yet.
- Keeping roots retains their reachable nodes. Losing every reference permits
  Python to reclaim unreachable objects; durable garbage collection is future work.
- This phase has no image support, file-upload processing or byte-storage benchmark.

The rope will refine `size` into character-based navigation and put text chunks
in leaves. The quadtree will use spatial regions instead of left/right character
ranges. Both retain this phase's central rule: construct new paths and share
unchanged immutable content.

## Viva questions

**What makes this persistent?** Old roots remain usable after updates because
no previously created node is modified.

**What is the difference between path copying and structural sharing?** Path
copying creates the edited leaf and affected ancestors. Structural sharing reuses
the untouched nodes between versions.

**Why does the example create three nodes?** The path contains the changed leaf,
its parent and the root. All three need replacements; the other four do not.

**Do you copy the entire tree recursively?** No. Replacement follows one path.
Reconstruction and inspection do traverse the whole reachable structure, but they
are separate operations with linear costs.

**Why does updating position 2 go to the right subtree first?** The left subtree
contains positions 0 and 1, so we subtract its size and look for local position 0
in the right subtree.

**How do you prove sharing rather than equal contents?** We use `is` assertions
and identity-based sets of actual Node objects.

**Does persistence mean saving to disk?** Not in this terminology. Persistence
preserves historical states; durability across restarts needs the later database.

**Can you edit an older version?** Yes. `replace` accepts any retained root,
producing an independent new root. That is the foundation of alternate timelines.

**Why is this not yet a rope?** Indices count fixed leaves, not characters, and
there are no split, join, insertion or deletion operations yet.
