# Chronova

A multimedia time machine built to explain persistent data structures.

## Working local prototype

The prototype includes a Flask workspace, persistent AVL rope, persistent
rectangular quadtree, SHA-256 deduplication, SQLite history, branches,
non-destructive restoration, text/image comparison, actual tree inspection, and
logical storage analytics. The original Phase 2 teaching example is retained.

The browser uses HTML, CSS, JavaScript, Canvas and SVG without a build tool, CDN,
paid API or version-control library. Three real photo demos are bundled locally and added once through the same
engines used for uploads. Existing user files are preserved on upgrades.
Photo sources and licensing are listed in [Photo credits](static/demo-photos/CREDITS.md).

## Run

Use Python 3.11 or newer (tested on Python 3.13.7). From this repository's root:

~~~sh
python3 -m venv .venv
source .venv/bin/activate
python3 -m pip install -r requirements.txt
python3 app.py
~~~

Open **http://127.0.0.1:5050**. Stop with Ctrl+C. Saved history lives in
instance/chronova.sqlite3 and survives restarts. Back up this database while the
application is stopped. Set the PORT environment variable to use another port.

Already have the installed dependencies? Running `python3 app.py` is enough.

## Demonstrate the application

The workspace opens on a picture. The everyday flow is:

1. Choose **Mountain lake**, **Forest light**, or **Coffee break**, or click **Upload & edit**.
2. Use **Draw**, **Erase**, colour and size. Extra tools are under **More tools**.
3. Click **Save picture**. A note is optional; saving does not open another dialog.
4. Click an older thumbnail, or move the history slider, to go back.
5. Open **Original vs edit**. The original is on the left and your current edit
   is on the right, including unsaved changes. A sliding comparison is optional.
6. **Download PNG** exports what you are editing. Saved images come from tree
   reconstruction; unsaved images come from the current Canvas. Browser downloads
   were verified as valid PNGs with pixels matching their subsequently saved versions.

Editing and saving an older picture automatically starts another edit without
discarding later versions. Switch between these under **More → Alternate edit**.
**Use this version** makes an old picture current by appending a restored version.

The side panel is visible by default: one real root and its immediate child
regions. Changed paths are orange, reused nodes are green. It also shows actual
changed/reused leaf-block counts. Unsaved previews use the real quadtree engine
in a memory-only overlay; they do not create database versions. Expand
**Full tree and node details** for depth, zoom, pan and node inspection. Storage analytics are under
**More → Storage details**; the complete version graph is under
**About Chronova → See all alternate edits**.

Text files remain available in the collapsed **Text files** section. Restart the
application to verify that saved versions and alternate edits remain available.

Unsaved drafts survive file/branch navigation within the same tab. They are kept
in memory only; save them before closing or reloading. Ctrl/Cmd+S opens Save.
Downloads include the current draft when unsaved edits exist; otherwise they
reconstruct the selected saved version.

## Test and benchmark

~~~sh
python3 -m unittest discover -s tests -v
node tests/test_text_io.cjs
python3 -m benchmarks.storage_benchmark
~~~

Node.js is needed only for the optional JavaScript tests, not for running the app.
The Python suite currently contains 32 tests. The JavaScript suite checks eight
Unicode/line-ending round trips. The simplified picture layout, thumbnail history,
original/edit comparison (including a draft), side diagram, upload, editing,
saving and both saved/draft downloads were checked in the browser. HTTP
serving, assets and API behavior are also covered by checks.

[Measured benchmark output](docs/benchmark-results.json) includes localized text,
localized image, global image and tiny-text scenarios. Measurements count exact
logical payload/ID/JSON bytes, not Python heap size or per-file physical SQLite
allocation. Both approaches include equivalent metadata and reconstructed
UTF-8/RGBA representations. See the guide for the full accounting definition.

## Architecture and learning

- [Prototype guide](docs/prototype-guide.md): architecture, algorithms, API,
  complexity, measurement details, limitations and viva answers.
- [Phase 2 guide](docs/phase-02-persistent-trees.md): the original four-leaf lesson.
- [Demo walkthrough](docs/demo-workflow.md): a reproducible evaluation script.

~~~text
Browser editors / timeline / SVG trees
                   │ HTTP
                Flask API                    app.py
                   │
             Workspace service               chronova/services/workspace.py
              /             \
       AVL rope          Quadtree             chronova/dsa/
              \             /
           Content-addressed store            chronova/storage/repository.py
                   │
                SQLite
~~~

Each version holds a root ID and parent version ID. Branches hold named head
references. Nodes and chunks are immutable; changing branch heads never changes
historical content. The database is the primary history store, not hidden
whole-file snapshots.

## Prototype limits

- Local, single-user Flask development server; no accounts or cloud deployment.
- UTF-8 text: at most 512 KiB. Photo uploads: JPG, PNG or WebP up to 24 million
  pixels, 10,000 pixels per side, and 24 MiB per request. Larger photos are
  automatically resized to an editing copy of at most 2 million pixels and
  4,096 per side. EXIF orientation is applied. Reconstruction preserves this
  imported editing copy, rather than the full-resolution source. Binary NUL text
  is rejected.
- JPEG history preserves initially decoded RGBA pixels, not original JPEG bytes,
  EXIF metadata or color profiles. Downloads use PNG.
- Text highlighting is basic lexical highlighting, not a complete language parser.
  Browser edits preserve untouched original line endings; newly inserted line
  endings follow the original CRLF/CR convention where applicable.
- Saving scans the full draft. Widely separated text edits replace their enclosing
  middle range. Persistent AVL leaves may become small after repeated edits;
  minimum-size leaf coalescing is not implemented.
- The full-history cleanup sweep is linear in retained history on each save.
  This favors correctness and transparent accounting over production throughput.
- The detailed tree view caps a response at 2,500 occurrences. Counts still use all
  reachable unique nodes. Reduce depth to inspect larger structures.
- Image undo uses transient full Canvas buffers, capped approximately at 32 MiB
  per active undo stack and at most 20 steps. This is editing memory, not saved
  version storage. Retained branch drafts can add memory usage.
- Image difference blocks use a fixed 32 × 32 grid; odd-sized quadtree leaves may
  have different boundaries. Different sizes align top-left and use footprint union.
- Logical storage can exceed full copies. Physical SQLite pages and indexes are
  reported for the whole workspace separately.

## Original Phase 2 example

This standalone standard-library lesson remains runnable:

```sh
python3 -m examples.persistent_tree_demo
python3 -m unittest tests.test_persistent_binary_tree -v
```

The demo prints both trees, their reconstructed contents, an alternate edit from
the original root, and real sharing counts. For the two main versions:

```text
Version 1 reconstructed: ['A', 'B', 'C', 'D']
Version 2 reconstructed: ['A', 'B', 'X', 'D']
Alternate from version 1: ['Z', 'B', 'C', 'D']

Nodes in version 1: 7
Nodes in version 2: 7
New nodes for version 2: 3
Reused nodes in version 2: 4
Unique nodes across versions 1 and 2: 10
Left subtree is the same object: True
Identical edit returns the same root: True
```

The tests should report `Ran 10 tests` followed by `OK` (runtime varies).

These are node counts, not memory-byte savings. Two independently constructed
four-leaf trees would contain 14 nodes; these two persistent versions share four
and contain 10 unique nodes. Retaining a third branch adds further nodes and is
deliberately excluded from this two-version count. The prototype's storage engine
and benchmarks provide separate logical byte accounting.

## Files

- `chronova/dsa/persistent_binary_tree.py`: the independently testable engine.
- `examples/persistent_tree_demo.py`: a terminal visualization of actual objects.
- `tests/test_persistent_binary_tree.py`: invariants and history tests, including
  seeded edits compared against independent list snapshots used only by tests.
- [Phase 2 learning guide](docs/phase-02-persistent-trees.md): concepts, code
  walkthrough, dry run, complexity, limitations, and viva questions.

The later prototype adds character indexing, split/join, AVL balancing and durable
storage without changing this original teaching example.

Bundled source JPEG demo assets are application assets, outside the per-file
logical version-store comparison. Transient comparison images and preview-tree
nodes stay in memory; they are not persisted as hidden snapshots.
