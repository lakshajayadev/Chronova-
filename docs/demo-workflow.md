# Evaluation walkthrough

Run `python3 app.py` and open http://127.0.0.1:5050. The first launch seeds two
clearly described sample files. They are real stored versions, not mock counters.

## Image history

1. The workspace opens the real Mountain lake photograph. Forest light and
   Coffee break are also ready to demonstrate. Upload & edit accepts your own photos.
2. The side diagram shows a real root and four immediate child regions. Orange
   means changed, green means reused. Hover a node to see its
   spatial rectangle. Click it to inspect its actual hash and child references.
3. With Draw, make one small mark. The draft indicator appears.
4. Enter the optional note “Small mark near the planter” and click Save picture.
5. Explain the new/shared counts. They compare the saved root with its parent;
   they count unique node IDs, not copies of the displayed occurrences.
6. Click the Original thumbnail. Verify the mark vanishes.
7. Draw a different mark on the original and save. Chronova automatically creates
   an alternate edit rather than overwriting the later pictures.
8. Under More → Alternate edit, switch between Main edit and Another edit 1.
9. In Original vs edit, inspect the labelled Original photo and Your edit images.
   Unsaved changes are included. Sliding view and Changed pixels are optional.
10. In More → Storage details, explain that both branches contribute to retained history.
11. In More tools, apply Make black & white, save, and compare storage growth. Explain that a
    global transformation can change most leaves.
12. At an older version, click Use this version. Open About Chronova → See all
    alternate edits to verify that later graph nodes remain present. Download
    the selected saved version as PNG.

## Text history

1. Expand Text files and open Field notes.md. Expand Full tree and node details, then select a
   leaf to highlight its character range.
2. Change a short phrase and save. Inspect the changed root and shared subtrees.
3. Insert a line, save, then remove a phrase and save again.
4. Open Original vs edit; explain added/deleted/replaced line colors.
5. Use More → Start another edit at an old point and make a different edit.
6. Switch branches and reconstruct each history through the timeline.

## Durability and correctness

1. Save every draft, stop Flask, and run it again.
2. Reopen the branches and historical versions. The same saved roots remain in
   SQLite; the sample seeder does not overwrite them.
3. Run `python3 -m unittest discover -s tests -v` to show automated verification.
4. Run `node tests/test_text_io.cjs` for newline/Unicode editor conversion.
5. Run `python3 -m benchmarks.storage_benchmark` and discuss both positive and
   negative savings. Different edit patterns produce different results.

The browser's unsaved drafts and undo buffers are transient editing aids. They do
not survive a reload and do not replace the persistent engines.

Download PNG also works before saving. The exported file includes the current
canvas edit. Large uploaded phone photos are resized to the documented editing
limits; history reconstructs that imported copy exactly.
