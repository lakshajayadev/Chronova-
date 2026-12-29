# Chronova prototype — architecture and DSA guide

## From an edit to a version

The browser submits a UTF-8 text draft or a PNG encoding of the Canvas. Flask
validates it. Workspace coordinates the rope/quadtree, then records a version and
advances a branch head in one SQLite transaction.

~~~mermaid
flowchart TD
    UI[Browser: editor, history, comparison, tree]
    API[Flask API]
    WS[Workspace service]
    R[Persistent AVL rope]
    Q[Persistent rectangular quadtree]
    S[Content-addressed Store]
    DB[(SQLite)]
    UI <--> API
    API <--> WS
    WS <--> R
    WS <--> Q
    R <--> S
    Q <--> S
    WS <--> S
    S <--> DB
~~~

No Git operations participate in file version storage.

## Essential DSA versus supporting components

The manually implemented DSA components are the AVL rope's weights, rotations,
split/join and traversal; the quadtree's spatial recursion and reconstruction;
hash-based content lookup; path copying; graph reachability using sets/stacks;
and parent-linked version histories.

SHA-256 is supplied by hashlib. Text line comparison uses difflib. SQLite,
Flask, Pillow, NumPy, Canvas, SVG layout, upload validation and CSS support the
algorithms; we do not claim to have implemented those libraries ourselves.

The Python engines import no Flask or frontend code and can run against an
in-memory Store. Storage is abstracted behind put_node, node, put_chunk and chunk.

## Immutability and IDs

A chunk ID is the SHA-256 hex digest of its exact payload bytes. A node ID is the
digest of its canonical UTF-8 JSON representation, including its type, dimensions
or weights and child/chunk references. The database stores hex IDs as 64 ASCII
bytes rather than 32-byte binary digests.

put_node/put_chunk use INSERT OR IGNORE; application code never updates immutable
records. Store returns fresh dictionaries, so mutating a caller's dictionary
cannot alter a cached or stored node. Reads verify SHA-256 on their first uncached
load. Nodes with equal canonical content have the same ID.

This is content deduplication, distinct from Python's interning or equality.
The original Phase 2 example uses object identity; durable engines use IDs.

## Persistent rope: logic before implementation

Text is split into leaves of at most 192 Python Unicode characters. Internal nodes
store total character length, newline count and height. UTF-8 storage bytes are
counted separately. A node's child references are IDs, conceptually pointers.

~~~text
             root (length 12)
            /                \
       "Good " (5)      "morning" (7)
~~~

To insert at position 5, split the rope into before/after trees, build leaves for
the new text, then join all three:

~~~python
left, right = rope.split(root, 5)
new_root = rope.join(rope.join(left, rope.build("bright ")), right)
~~~

Result: Good bright morning. The original root still reconstructs Good morning.

split has boundary base cases: position 0 returns (empty, original), and the end
returns (original, empty). Inside a leaf it splits the string. At a branch it
uses the left child's character length to choose a side, then joins the remaining
pieces while returning from recursion.

join descends the taller tree until heights are compatible. balance performs
single/double AVL rotations by creating replacement nodes. It never rewires an
existing node. Height difference at each branch stays at most one.

replace(root, start, end, text) splits at start, splits the remainder at end-start,
discards that middle from the new root, and joins left + inserted + right.
insert and delete are special cases. Discarding from the new root does not delete
content still reachable from historical roots.

The full-draft update reconstructs the base text and finds its common prefix and
suffix with the submitted text. Only the differing middle is replaced. This is
deliberately conservative for widely separated edits. Byte-identical nodes/chunks
are still deduplicated by hashing.

See chronova/dsa/rope.py: split, join, balance, replace and update.

## Persistent quadtree: logic before implementation

A digital image is a grid of RGBA byte quadruples. A leaf stores a rectangular
block's exact row-major bytes; a branch stores ordered child IDs and dimensions.

~~~text
                image root
            /     |     |     \
           NW     NE    SW     SE
           |
     divide further until blocks are at most 32 × 32
~~~

regions(width, height) divides each splittable axis into floor/remaining halves.
A width of 67 becomes 33 and 34. A 1 × 97 region splits only along its height.
No padded pixels or empty rectangles are stored.

build(pixels, previous) scans blocks, hashes exact bytes, and returns the existing
ID if unchanged. Changed leaves produce new IDs. On recursion return, a parent
reuses its old ID if every child ID is unchanged; otherwise it creates a new node.
Dimension changes invalidate the previous partition for that region.

For a 128 × 128 random image, changing one pixel changes one 32 × 32 leaf and two
ancestors: three new nodes. The automated test checks this exact result and all
reconstructed pixels.

reconstruct allocates an output array, visits children with computed x/y offsets,
and copies leaf bytes into their rectangles. Recursion stops at leaves.
NumPy processes bytes; the recursive spatial structure is implemented manually.

The browser edits a full working Canvas and maintains temporary undo buffers.
Only the submitted PNG's decoded pixels enter the persistent store. Transparent
Canvas pixels are subject to browser color/premultiplication behavior; exact
reconstruction is defined relative to the decoded PNG submitted at save time.

## Versions, branches and restoration

~~~text
v1 ── v2 ── v3       main head
       \
        v4            alternate head
~~~

The version history has one parent per version. A named branch points to a head.
Creating a branch initially stores only that pointer. Before saving, the service
checks that the submitted base equals the branch head under BEGIN IMMEDIATE, so
two concurrent/outdated saves cannot silently overwrite each other.

Restoring v1 on main appends v5 with parent v3 and root equal to v1's root. It
does not move main backward or delete v2/v3. Restore may add metadata only.

Each content root describes a tree of occurrences. Across roots, shared node IDs
form a DAG. Identical subtrees can also occur at different places within a root.
The visualization tracks occurrence paths separately from node IDs so image
rectangles and text offsets remain correct.

Tree colors mean “present/absent in the comparison root,” not “inserted into the
database just now.” A node can already exist on a different branch.

## Reconstruction and integrity

Text traversal concatenates leaf chunks in order. Image traversal writes exact
bytes into the output rectangle. Historical download uses this traversal rather
than a stored full-file snapshot. JPEG output uses PNG to avoid another lossy
encoding. Original JPEG/PNG metadata is not retained.

After saving, prune_unreferenced sweeps intermediate split/join objects that are
unreachable from every saved root. The sweep never deletes historical reachable
content. Version creation, branch advancement and this cleanup share a transaction.
This prototype sweep is intentionally simple and can be expensive for long histories.

## Comparison

Text comparison uses difflib.SequenceMatcher line opcodes and renders aligned
added/deleted/replaced rows. Added and removed counts count both sides of a
replacement. Changed rows count aligned non-equal rows. Line-ending-only changes
are identified separately when split lines are otherwise equal. Worst-case
SequenceMatcher work can be quadratic for repetitive inputs.

Image comparison checks all four channels. Images align at the top left;
presence differences count even if missing pixels would otherwise look
transparent. Pixel percentage divides by the union of the two image footprints.
The rectangular canvas outside that union is excluded. Changed blocks use an
explicit fixed 32 × 32 grid, not a claim that all quadtree partitions coincide.

The response includes real changed-pixel counts, changed blocks and a generated
PNG heatmap; these derived previews are sent to the browser, not saved to disk.

## Storage accounting

For one file, take the union of reachable node IDs and chunk IDs across all saved
versions. Identical stored content shared with another file is charged once to
each file's independent report; reports are not additive workspace totals.

Persistent logical bytes equal:

1. Unique chunk payload bytes.
2. 64 UTF-8 bytes per unique chunk hash ID.
3. Canonical UTF-8 JSON bytes plus its 64-byte ID for each unique node.
4. Canonical UTF-8 JSON for the file, every version, and branch records.

The full-copy baseline sums every reconstructed UTF-8 text or RGBA pixel payload
and adds the same file/version/branch metadata. This intentionally holds metadata
constant to isolate content/structure cost. It is not a prediction for a different
commercial version-control format.

Savings = 100 × (1 − persistent logical bytes / full-copy logical bytes).
Negative savings are displayed as additional storage.

Original compressed upload bytes are informational only. SQLite page allocation,
indexes, unused space and any WAL bytes are reported separately for the whole
workspace. There are no permanently stored full-file previews. The growth chart
accumulates each version's new reachable objects and version metadata; its branch
metadata reflects the current branch state rather than historical branch creation.

## Actual benchmark results

Run `python3 -m benchmarks.storage_benchmark`. It uses temporary databases and the
same save/analytics services, leaving the workspace database untouched.

| Scenario, 9 versions each | Persistent bytes | Full-copy bytes | Saved |
| --- | ---: | ---: | ---: |
| Localized text edits | 195,016 | 398,975 | 51.12% |
| Localized image edits | 332,303 | 2,361,383 | 85.93% |
| Global image changes | 2,576,876 | 2,361,380 | −9.13% |
| Tiny text | 8,860 | 2,124 | −317.14% |

These are specific reproducible scenarios, not guaranteed savings. Full output,
including machine-dependent timings and overhead, is in benchmark-results.json.
The tiny-text result is evidence that retained content efficiency alone is not
enough: tree and metadata overhead must be included.

## Complexity

Let C be text characters, L rope leaves, M inserted characters, P image pixels,
B image blocks, k changed blocks, and H the retained reachable history.

| Operation | Core work / end-to-end qualification |
| --- | --- |
| Rope split/join | Logarithmic tree navigation on AVL trees; content hashing/leaf slicing adds bounded chunk work |
| Known rope replacement | Boundary path work plus O(M) to build inserted text; immutable joins may create intermediate nodes |
| Save full text draft | O(C + new characters) scanning/reconstruction, plus tree edits and O(H) cleanup |
| Reconstruct text | O(C) output plus traversal |
| Known changed image blocks | Up to O(k log B) ancestor work plus changed pixel payload processing |
| Save full image draft | O(P) decoding/hash scanning plus node work and O(H) cleanup |
| Reconstruct image | O(P) plus tree traversal |
| Create branch / restore | Constant number of records; SQLite lookup/index and transaction costs also apply |
| Tree inspection | Linear in reachable graph/occurrences, subject to display cap |
| Image comparison | O(P) over the bounding canvas; bounded by upload limits |
| Analytics | Traverses every retained version's graph; repeated sharing can be revisited |

Hash lookup has expected constant lookup work after computing the hash; hashing
the payload itself is linear in its byte length. Node JSON is small for these
bounded-arity trees. Minimum leaf coalescing and incremental garbage collection
would be useful later optimizations, not implemented claims.

## HTTP API

| Method | Route | Purpose |
| --- | --- | --- |
| GET / POST | /api/files | List files / multipart upload |
| GET | /api/files/id | File, branches, version records |
| GET | /api/versions/id | Version and reconstructed text or image dimensions |
| GET | /api/versions/id/content | Reconstruct text or PNG; download=1 downloads |
| POST | /api/files/id/versions | Save text or PNG data URL, base_version, branch_id, message |
| POST | /api/files/id/branches | Create named branch from version_id |
| POST | /api/files/id/restore | Restore version_id using branch_id and expected_head |
| GET | /api/versions/id/tree | Actual nodes, against comparison, depth limit |
| GET | /api/nodes/hash | Actual node, references and leaf payload details |
| GET | /api/files/id/analytics | Logical storage and growth series |
| GET | /api/compare?a=id&b=id | Text diff or image comparison |

This is a local single-user tool, not a public authenticated service.

## Verification and remaining limits

The Python suite tests history, randomized edits, AVL invariants, image bytes,
non-square/odd/narrow images, localized/global changes, branches, restore, stale
saves, deduplication, unreferenced cleanup, database reopening, corrupt-node
detection, invalid uploads, empty text, JPEG decoding, storage accounting, and
frontend asset delivery. JavaScript tests cover eight newline/Unicode round trips.

HTTP serving and JavaScript syntax were verified. The simplified picture layout,
thumbnail navigation, default comparison slider and optional tree panel were
checked through the browser. This does not replace a complete automated
end-to-end test suite for every editing and navigation combination.

Additional limits: no merge operation, history deletion, accounts, cloud sync,
mobile editing optimizations, advanced syntax parser, EXIF preservation or streaming
uploads. Undo and unsaved branch drafts are in-memory only. Saves scan full drafts,
and the cleanup sweep scans retained history. See README for upload/display limits.

## Viva questions and answers

**Why use a rope rather than one string?** It gives weighted character navigation
and can share unchanged chunks/subtrees across versions. Copying strings duplicates
unchanged content; ropes pay node overhead instead.

**What keeps the rope balanced?** Height-aware joins and immutable AVL rotations.
Randomized edit tests check every branch's height difference.

**Why a quadtree rather than a linked list of image blocks?** It organizes regions
spatially and connects a local change to a small set of ancestor regions.

**Why might a global filter be worse than full copies?** Nearly all blocks change,
so sharing disappears while tree and hash-ID overhead remains.

**How do you show the visualization is real?** Its IDs, children, payloads, weights
and regions come from stored nodes returned by the API. Colors compare reachable
ID sets of actual roots.

**What is a version root?** A stable starting reference for reconstruction. It
does not contain a full file and is not the same as the version's parent pointer.

**What is the role of the hash map?** SHA-256 identifies content; caches and indexed
SQLite primary keys find and deduplicate objects. Hashing still reads all bytes.

**Why preserve old roots instead of modifying them?** Multiple versions may share
their descendants. Mutation would corrupt several historical states at once.

**How does restoration avoid losing later work?** It appends a version whose parent
is the current head and whose root points to the selected historical content.

**Is the save operation logarithmic?** Only known localized tree-path work can be.
This prototype also decodes/scans full drafts and sweeps retained history.

## Real-photo workflow update

The application now bundles three real photographs: Mountain lake, Forest light
and Coffee break. Each is seeded once with an original and labelled edit, using
the actual quadtree/version service. Adding them to an existing database does
not replace existing files. Credits live in static/demo-photos/CREDITS.md.

Uploads accept JPG, PNG and WebP up to 24 million source pixels and a 24 MiB
request. EXIF orientation is applied. Sources above the editing limits are
resized to at most 2 million pixels / 4,096 pixels per side. The initial root
represents that imported editing copy; its pixels are reconstructed exactly.

Original vs edit compares the first stored photo with the current canvas,
including an unsaved draft. POST /api/compare-preview calculates actual pixel
differences without saving. It is a full-image operation, not logarithmic.

POST /api/picture-structure runs the same quadtree algorithm against a read-through
PreviewStore overlay in memory. The diagram displays the actual root and immediate
children and counts leaf blocks by their bounds and hashes. An 8 × 9 photo has
only a root leaf; the diagram does not invent four children. A test verifies that
the draft preview root equals the root obtained after saving those exact pixels,
and that preview requests do not insert chunks, nodes, versions or branches.

Draft previews require O(pixels) scanning and transient payload memory. They are
never hidden on-disk snapshots. The full stored-tree inspector remains available
under Full tree and node details.

Download PNG uses a browser Blob download rather than navigating away. Saved
content comes from backend reconstruction; an unsaved image comes from Canvas.
Both browser download paths were checked, and the exported PNG pixels matched
the corresponding saved/reconstructed image.
