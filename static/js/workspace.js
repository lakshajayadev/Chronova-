"use strict";
(() => {
  const $ = selector => document.querySelector(selector);
  const $$ = selector => [...document.querySelectorAll(selector)];
  const escapeHTML = value => String(value ?? "").replace(/[&<>"']/g, char => ({
    "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;"
  }[char]));
  const icon = name => '<svg><use href="#i-' + name + '"/></svg>';
  const S = {files: [], file: null, branch: null, version: null, view: "editor",
    dirty: false, drafts: new Map(), loading: false, saving: false, token: 0, treeToken: 0,
    draftRevision: 0, structureToken: 0, downloading: false};
  const bytes = number => {
    if (number < 1024) return number.toLocaleString() + " B";
    if (number < 1024 * 1024) return (number / 1024).toFixed(1) + " KiB";
    return (number / (1024 * 1024)).toFixed(2) + " MiB";
  };
  let toastTimer;
  function toast(message, error = false) {
    $("#toast").textContent = message;
    $("#toast").classList.toggle("error", error);
    $("#toast").hidden = false;
    clearTimeout(toastTimer);
    toastTimer = setTimeout(() => $("#toast").hidden = true, error ? 6500 : 3500);
  }
  function run(task) {
    return Promise.resolve().then(task).catch(error => {
      toast(error.message || "Something went wrong.", true);
      $("#app-status").textContent = "Action could not be completed";
    });
  }
  async function api(path, data) {
    const options = data === undefined ? {} : data instanceof FormData ?
      {method: "POST", body: data} :
      {method: "POST", headers: {"Content-Type": "application/json"}, body: JSON.stringify(data)};
    const response = await fetch("/api" + path, options);
    let result;
    try { result = await response.json(); }
    catch (_) { throw new Error("The local server returned an unexpected response."); }
    if (!response.ok) throw new Error(result.error || "Request failed.");
    return result;
  }
  function ask(title, description, label, submit, value = "", required = false, max = 200) {
    const dialog = $("#action-dialog");
    $("#dialog-title").textContent = title;
    $("#dialog-description").textContent = description;
    $("#dialog-label").textContent = label;
    $("#dialog-submit").textContent = submit;
    const input = $("#dialog-input");
    input.value = value;
    input.required = required;
    input.maxLength = max;
    return new Promise(resolve => {
      let answer = null;
      $("#action-form").onsubmit = event => {
        event.preventDefault();
        answer = input.value;
        dialog.close();
      };
      dialog.onclose = () => resolve(answer);
      dialog.showModal();
      input.focus();
      input.select();
    });
  }
  $("#dialog-close").onclick = $("#dialog-cancel").onclick = () => $("#action-dialog").close();
  const image = new window.ChronovaImageEditor(dirty => setDirty(dirty),
    callback => run(async () => {
      const value = await ask("Add text to the image", "Text will be placed where you clicked, using the selected colour and brush size.",
        "Text", "Place text", "", true);
      if (value !== null) callback(value);
    }), toast);
  const tree = new window.ChronovaTree(node => run(() => inspectNode(node)), node => {
    if (S.file?.kind === "image") image.highlight(node);
  });
  function draftKey() {
    return S.file && S.version ? S.file.id + ":" + S.branch.id + ":" + S.version.id : null;
  }
  function stash() {
    if (S.loading || !S.dirty || !draftKey()) return;
    S.drafts.set(draftKey(), {...(S.file.kind === "text" ? {text: $("#text-editor").value} : image.draft()),
      note: $("#version-note").value});
  }
  function setDirty(value) {
    S.dirty = value;
    S.draftRevision++;
    if (!value && draftKey()) S.drafts.delete(draftKey());
    $("#dirty-indicator").hidden = !value;
    $("#editor-state").textContent = value ? "Not saved yet" : "Your original is safe";
    $("#app-status").textContent = value ? "Save when you’re happy with your edit" : "All changes saved";
    if (S.file) $("#structure-footnote").textContent = value ?
      "Showing the saved root. Save your draft to see its new nodes." :
      "This is the stored content tree, separate from version history.";
    controls();
    clearTimeout(S.structureTimer);
    if (S.file?.kind === "image") {
      $("#simple-tree-status").textContent = value ? "Checking your unsaved edit…" : "Checking saved photo…";
      S.structureTimer = setTimeout(() => run(updatePictureStructure), 180);
    }
  }
  function controls() {
    const unavailable = !S.file || S.loading || S.saving;
    $("#save-button").disabled = unavailable || !S.dirty;
    $("#branch-button").disabled = unavailable;
    $("#download-button").disabled = unavailable || S.downloading;
    $("#branch-select").disabled = unavailable;
    $("#restore-button").disabled = unavailable;
    $("#latest-button").disabled = unavailable;
    $("#text-editor").readOnly = unavailable;
    $("#timeline-slider").disabled = unavailable;
    $("#version-note").disabled = unavailable;
    $("#structure-toggle").disabled = unavailable;
    $("#image-workspace").style.pointerEvents = unavailable ? "none" : "";
  }
  function versionLabel(id) {
    const index = S.file?.versions.findIndex(v => v.id === Number(id));
    return "v" + (index + 1);
  }
  function options(versions) {
    return versions.map(v => '<option value="' + v.id + '">' + versionLabel(v.id) + " · " + escapeHTML(v.message) + "</option>").join("");
  }
  async function refreshFiles() {
    S.files = (await api("/files")).files;
    const pictures = S.files.filter(file => file.kind === "image");
    $("#file-count").textContent = pictures.filter(file => file.demo).length;
    $("#no-pictures").hidden = pictures.length > 0;
    const fileButton = file =>
      '<button class="file-item ' + (file.id === S.file?.id ? "active" : "") + '" data-file="' + file.id + '" title="' + escapeHTML(file.name) + '">' +
      (file.kind === "image" ? '<img alt="" loading="lazy" src="/api/versions/' + file.head + '/content">' : icon("file")) +
      '<span><strong>' + escapeHTML(file.demo?.title || file.name) + "</strong><small>" +
      (file.demo ? "Original + edited demo" : file.version_count + " saved versions") + "</small></span></button>";
    $("#file-list").innerHTML = pictures.filter(file => file.demo).map(fileButton).join("");
    $("#uploaded-file-list").innerHTML = pictures.filter(file => !file.demo && !file.legacy_example).map(fileButton).join("");
    $("#legacy-file-list").innerHTML = pictures.filter(file => file.legacy_example).map(fileButton).join("");
    $("#text-file-list").innerHTML = S.files.filter(file => file.kind === "text").map(fileButton).join("");
    $$("[data-file]").forEach(button => {
      button.onclick = () => run(() => navigate(Number(button.dataset.file)));
    });
  }
  async function navigate(fileId, branchId, versionId, keepDraft = true) {
    if (S.saving) return;
    if (keepDraft) stash();
    const token = ++S.token;
    S.loading = true;
    controls();
    $("#app-status").textContent = "Opening saved version…";
    try {
      const file = await api("/files/" + fileId);
      if (token !== S.token) return;
      const branch = file.branches.find(b => b.id === branchId) || file.branches[0];
      const version = await api("/versions/" + (versionId || branch.head));
      if (token !== S.token) return;
      S.file = file;
      S.branch = branch;
      S.version = version;
      $("#simple-tree").replaceChildren();
      document.body.dataset.kind = file.kind;
      $("#text-files").open = file.kind === "text";
      $("#save-label").textContent = file.kind === "image" ? "Save picture" : "Save version";
      $("#edit-tab").textContent = file.kind === "image" ? "Edit picture" : "Edit text";
      $("#workspace-guidance").textContent = file.kind === "image" ?
        "Draw on the photo, save a version, or download your edit." : "Edit your text. Every saved version stays available.";
      const demo = S.files.find(item => item.id === file.id)?.demo;
      $("#photo-credit").hidden = !demo;
      if (demo) {
        $("#photo-credit").textContent = demo.credit;
        $("#photo-credit").href = demo.source;
      }
      $("#version-note").value = "";
      const draft = S.drafts.get(draftKey());
      $("#version-note").value = draft?.note || "";
      $("#file-name").textContent = $("#breadcrumb-name").textContent = demo?.title || file.name;
      $("#file-title-icon use").setAttribute("href", "#i-" + (file.kind === "text" ? "file" : "image"));
      $("#text-workspace").hidden = file.kind !== "text";
      $("#image-workspace").hidden = file.kind !== "image";
      if (file.kind === "text") {
        $("#text-editor").value = draft ? draft.text : version.text;
        $("#text-editor").scrollTop = $("#text-editor").scrollLeft = 0;
        highlightText();
      } else {
        await image.load("/api/versions/" + version.id + "/content", draft);
        if (token !== S.token) return;
        $("#editor-stats").textContent = version.width + " × " + version.height + " pixels";
      }
      $("#structure-title").textContent = file.kind === "text" ? "Inside your text" : "A simple picture tree";
      $("#structure-description").textContent = file.kind === "text" ?
        "Text chunks that haven’t changed are used again. This is a persistent rope." :
        "One photo, split into four areas. Orange means changed; green means reused.";
      $("#editor-label").textContent = file.kind === "text" ? "DOCUMENT" : "IMAGE CANVAS";
      $("#editor-format").textContent = file.kind === "text" ? file.name.split(".").at(-1).toUpperCase() + " / UTF-8" : "LOSSLESS RGBA";
      $("#tree-depth").value = file.kind === "image" ? "2" : "4";
      $("#node-type").textContent = "—";
      $("#node-details").innerHTML = icon("tree") + "<p>Select a node to inspect its contents and references.</p><small>Scroll to zoom. Drag to pan.</small>";
      renderSelectors();
      renderTimeline();
      $("#tree-against").innerHTML = '<option value="">Parent version</option>' + options(file.versions);
      if ($("#advanced-tree").open || file.kind === "text") await loadTree();
      if (token !== S.token) return;
      S.loading = false;
      setDirty(Boolean(draft));
      await refreshFiles();
      if (S.view === "compare") await compare();
      if (S.view === "analytics") await analytics();
    } finally {
      if (token === S.token) {
        S.loading = false;
        controls();
      }
    }
  }
  function renderSelectors() {
    $("#branch-select").innerHTML = S.file.branches.map(b =>
      '<option value="' + b.id + '">' + escapeHTML(b.name === "main" ? "Main edit" : b.name) + "</option>").join("");
    $("#branch-select").value = S.branch.id;
    $("#compare-a").innerHTML = $("#compare-b").innerHTML = options(S.file.versions);
    $("#compare-a").value = S.file.versions[0].id;
    $("#compare-b").value = S.version.id;
    $("#file-summary").textContent = "Your original is always kept";
    $("#bottom-branch").textContent = S.branch.name + " / " + versionLabel(S.version.id);
    $("#historical-banner").hidden = S.version.id === S.branch.head;
    $("#historical-text").textContent = "This is an older version. You can edit it without losing your newer pictures.";
  }
  function ancestry() {
    const byId = new Map(S.file.versions.map(v => [v.id, v]));
    const list = [];
    let current = byId.get(S.branch.head);
    while (current) { list.unshift(current); current = byId.get(current.parent_id); }
    return list;
  }
  function renderTimeline() {
    const path = ancestry();
    $("#timeline-slider").max = path.length - 1;
    const index = path.findIndex(v => v.id === S.version.id);
    $("#timeline-slider").value = Math.max(0, index);
    $("#timeline-position").textContent = index >= 0 ? (index + 1) + " of " + path.length : "Another edit";
    $("#current-version").textContent = S.branch.name === "main" ? "" : S.branch.name;
    $("#version-message").textContent = S.version.message;
    $("#version-time").textContent = new Date(S.version.created_at).toLocaleString([], {
      day: "numeric", month: "short", year: "numeric", hour: "2-digit", minute: "2-digit"});
    $("#version-strip").innerHTML = path.map((version, position) =>
      '<button class="version-thumbnail ' + (version.id === S.version.id ? "selected" : "") + '" data-version="' +
      version.id + '" aria-pressed="' + (version.id === S.version.id) + '" title="' + escapeHTML(version.message) + '">' +
      (S.file.kind === "image" ? '<img alt="' + (position === 0 ? "Original picture" : "Saved edit " + position) +
        '" loading="lazy" src="/api/versions/' + version.id + '/content">' : '<span class="text-thumbnail">' + icon("file") + "</span>") +
      "<span>" + (position === 0 ? "Original" : "Edit " + position) + "</span></button>").join("");
    $$("#version-strip button").forEach(button => {
      button.onclick = () => run(() => navigate(S.file.id, S.branch.id, Number(button.dataset.version)));
    });
    const svg = $("#history-svg");
    svg.replaceChildren();
    const positions = new Map(), lanes = new Map();
    S.file.branches.forEach((branch, index) => lanes.set(branch.id, index));
    S.file.versions.forEach((version, index) => positions.set(version.id, {
      x: 28 + index * 92, y: 34 + (lanes.get(version.branch_id) || 0) * 38}));
    const width = Math.max(360, S.file.versions.length * 92 + 100);
    const height = Math.max(118, S.file.branches.length * 38 + 50);
    svg.setAttribute("viewBox", "0 0 " + width + " " + height);
    svg.style.minWidth = width + "px";
    svg.style.height = height + "px";
    for (const version of S.file.versions) {
      const point = positions.get(version.id), parent = positions.get(version.parent_id);
      if (parent) svg.append(tree.element("path", {class: "history-line " + (parent.y !== point.y ? "alternate" : ""),
        d: "M" + parent.x + "," + parent.y + " C" + (point.x - 45) + "," + parent.y + " " + (point.x - 45) + "," + point.y + " " + point.x + "," + point.y}));
    }
    for (const version of S.file.versions) {
      const point = positions.get(version.id);
      const group = tree.element("g", {class: "history-node " + (version.id === S.version.id ? "current" : ""),
        tabindex: "0", role: "button", "aria-label": versionLabel(version.id) + ": " + version.message});
      group.append(tree.element("circle", {cx: point.x, cy: point.y, r: version.id === S.version.id ? 6 : 4}));
      group.append(tree.element("text", {x: point.x, y: point.y + 23, "text-anchor": "middle"}, versionLabel(version.id)));
      group.append(tree.element("title", {}, version.message));
      group.onclick = () => run(() => {
        const currentPath = ancestry();
        const branch = currentPath.some(v => v.id === version.id) ? S.branch.id :
          (S.file.branches.find(b => b.id === version.branch_id)?.id || S.branch.id);
        return navigate(S.file.id, branch, version.id);
      });
      group.onkeydown = event => { if (event.key === "Enter") group.onclick(); };
      svg.append(group);
    }
    S.file.branches.forEach(branch => {
      const p = positions.get(branch.head);
      if (!p) return;
      const sameHeads = S.file.branches.filter(b => b.head === branch.head);
      const offset = sameHeads.indexOf(branch);
      svg.append(tree.element("text", {class: "history-label", x: p.x + 12, y: p.y - 12 - offset * 12}, branch.name));
    });
  }
  function highlightText() {
    const text = $("#text-editor").value;
    const extension = S.file?.name.split(".").at(-1).toLowerCase();
    const markdown = extension === "md";
    $("#syntax-preview code").innerHTML = text.split("\n").map(line => {
      if (markdown) {
        if (/^#{1,6}\s/.test(line)) return '<span class="syntax-heading">' + escapeHTML(line) + "</span>";
        const match = line.match(/^(\s*(?:[-*+]|\d+\.)\s)(.*)$/);
        if (match) return '<span class="syntax-mark">' + escapeHTML(match[1]) + "</span>" + escapeHTML(match[2]);
        return escapeHTML(line);
      }
      // Basic lexical highlighting; this is not a parser or language server.
      const tokens = /(\/\/.*$|#.*$|"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'|\b(?:def|class|return|if|else|elif|for|while|import|from|const|let|function|async|await|try|except|true|false|null|None|True|False|int|void|include)\b|\b\d+(?:\.\d+)?\b)/g;
      return line.split(tokens).map((token, index) => {
        if (index % 2 === 0) return escapeHTML(token);
        const cls = /^(#|\/\/)/.test(token) ? "comment" : /^["']/.test(token) ? "string" : /^\d/.test(token) ? "number" : "keyword";
        return '<span class="syntax-' + cls + '">' + escapeHTML(token) + "</span>";
      }).join("");
    }).join("\n") + "\n";
    const count = text.split("\n").length;
    $("#line-numbers").textContent = Array.from({length: count}, (_, i) => i + 1).join("\n");
    $("#editor-stats").textContent = count + " lines · " + [...text].length.toLocaleString() + " characters · UTF-8";
    syncScroll();
  }
  function syncScroll() {
    $("#syntax-preview").scrollTop = $("#text-editor").scrollTop;
    $("#syntax-preview").scrollLeft = $("#text-editor").scrollLeft;
    $("#line-numbers").scrollTop = $("#text-editor").scrollTop;
  }
  $("#text-editor").oninput = () => {
    highlightText();
    setDirty($("#text-editor").value !== window.ChronovaText.normalize(S.version.text));
  };
  $("#text-editor").onscroll = syncScroll;
  $("#text-editor").onkeydown = event => {
    if (event.key === "Tab") {
      event.preventDefault();
      const editor = event.target;
      editor.setRangeText("    ", editor.selectionStart, editor.selectionEnd, "end");
      editor.dispatchEvent(new Event("input"));
    }
  };
  async function loadTree() {
    if (!S.version) return;
    const versionId = S.version.id, token = ++S.treeToken;
    const reference = $("#tree-against").value;
    const result = await api("/versions/" + versionId + "/tree?depth=" + $("#tree-depth").value +
      (reference ? "&against=" + reference : ""));
    if (token !== S.treeToken || versionId !== S.version.id) return;
    tree.set(result.nodes);
    $("#node-total").textContent = result.total;
    $("#node-new").textContent = result.new;
    $("#node-reused").textContent = result.reused;
    $("#tree-reference").textContent = result.against ? "vs " + versionLabel(result.against) : "first root";
    $("#structure-footnote").textContent = result.truncated ? "Display limited to 2,500 occurrences. Reduce depth to inspect a smaller tree." :
      S.dirty ? "Showing the saved root. Save your draft to see its new nodes." :
      "This is the stored content tree, separate from version history.";
  }
  async function updatePictureStructure() {
    if (!S.version || S.file.kind !== "image" || S.loading) return;
    const versionId = S.version.id, revision = S.draftRevision, token = ++S.structureToken;
    const request = {version_id: versionId, against: S.file.versions[0].id};
    if (S.dirty) request.image = image.png();
    const result = await api("/picture-structure", request);
    if (token !== S.structureToken || versionId !== S.version.id || revision !== S.draftRevision) return;
    const host = $("#simple-tree");
    host.replaceChildren();
    const svg = tree.element("svg", {viewBox: "0 0 240 212", role: "img",
      "aria-label": "Actual photo root and its " + result.parts.length + " child regions"});
    const makeNode = (x, y, width, label, changed, id, region) => {
      const group = tree.element("g", {class: "simple-node " + (changed ? "changed" : "kept"),
        tabindex: "0", role: "button", "aria-label": label + ": " + (changed ? "changed" : "reused")});
      group.append(tree.element("rect", {x: x - width / 2, y: y - 19, width, height: 39, rx: 4}));
      group.append(tree.element("text", {x, y: y - 2, "text-anchor": "middle"}, label));
      group.append(tree.element("text", {x, y: y + 11, "text-anchor": "middle", class: "simple-node-state"}, changed ? "new path" : "reused"));
      group.append(tree.element("title", {}, "Actual node " + id));
      group.onmouseenter = () => image.highlight(region);
      group.onmouseleave = () => image.highlight(null);
      group.onclick = () => {
        image.highlight(region);
        $("#simple-tree-status").textContent = label + " · " + (changed ? "changed" : "reused") + " · node " + id.slice(0, 8);
      };
      group.onkeydown = event => { if (event.key === "Enter") group.onclick(); };
      return group;
    };
    result.parts.forEach((part, index) => {
      const x = index % 2 ? 179 : 61, y = index < 2 ? 105 : 176;
      svg.append(tree.element("path", {class: "simple-edge",
        d: "M120,47 C120," + (y - 32) + " " + x + "," + (y - 42) + " " + x + "," + (y - 19)}));
    });
    svg.append(makeNode(120, 28, 110, "Photo root", result.changed, result.root,
      {x: 0, y: 0, width: result.width, height: result.height}));
    result.parts.forEach((part, index) => svg.append(makeNode(index % 2 ? 179 : 61, index < 2 ? 105 : 176,
      105, part.label, part.changed, part.id, part)));
    host.append(svg);
    $("#blocks-changed").textContent = result.changed_blocks;
    $("#blocks-kept").textContent = result.unchanged_blocks;
    $("#simple-tree-status").textContent = result.draft ?
      "Live preview of your unsaved edit. Original root is kept." :
      result.changed ? "Saved photo compared with its original. Original root is kept." : "Original photo. All blocks are unchanged.";
  }

  async function download() {
    if (!S.version || S.loading || S.saving || S.downloading) return;
    const file = S.file, version = S.version, draft = S.dirty;
    S.downloading = true;
    controls();
    try {
      let blob;
      if (file.kind === "image" && draft) {
        blob = await new Promise(resolve => image.canvas.toBlob(resolve, "image/png"));
        if (!blob) throw new Error("Could not export this picture. Try saving it first.");
      } else if (file.kind === "text" && draft) {
        blob = new Blob([window.ChronovaText.applyDraft(version.text, $("#text-editor").value)], {type: "text/plain;charset=utf-8"});
      } else {
        const response = await fetch("/api/versions/" + version.id + "/content");
        if (!response.ok) throw new Error("The saved picture could not be downloaded.");
        blob = await response.blob();
      }
      const name = file.kind === "image" ? file.name.replace(/\.[^.]+$/, "") +
        (draft ? "-your-edit" : "-" + versionLabel(version.id)) + ".png" : file.name;
      const url = URL.createObjectURL(blob);
      const anchor = document.createElement("a");
      anchor.href = url;
      anchor.download = name;
      anchor.hidden = true;
      document.body.append(anchor);
      anchor.click();
      anchor.remove();
      setTimeout(() => URL.revokeObjectURL(url), 60000);
      toast("Download started: " + name);
    } finally { S.downloading = false; controls(); }
  }
  async function inspectNode(occurrence) {
    const versionId = S.version.id;
    const node = await api("/nodes/" + occurrence.id);
    if (versionId !== S.version.id) return;
    $("#node-type").textContent = node.type;
    let rows = [["ID", node.id], ["State", occurrence.shared ? "Shared with comparison root" : "Absent from comparison root"]];
    const parent = tree.data.find(item => item.path === occurrence.parent);
    rows.push(["Parent", parent ? parent.id : "Root of " + versionLabel(S.version.id)]);
    if (node.children) rows.push(["Children", node.children.join("\n")]);
    if (node.chunk) rows.push(["Chunk", node.chunk], ["Payload", bytes(node.payload_bytes)]);
    if (node.length !== undefined) rows.push(["Weight", node.length + " characters"], ["Height", node.height]);
    if (node.width) rows.push(["Region", occurrence.x + ", " + occurrence.y + " / " + node.width + " × " + node.height]);
    $("#node-details").innerHTML = "<dl>" + rows.map(([key, value]) =>
      "<dt>" + escapeHTML(key) + "</dt><dd>" + escapeHTML(value) + "</dd>").join("") + "</dl>" +
      (node.text !== undefined ? "<pre>" + escapeHTML(node.text) + "</pre>" :
        node.first_rgba_bytes ? "<pre>First RGBA bytes:\n" + escapeHTML(node.first_rgba_bytes.join(", ")) + "</pre>" : "");
    if (S.file.kind === "image") image.highlight(occurrence);
    else if (S.dirty) toast("This node belongs to the saved version. Save the draft before mapping its text.");
    else {
      // Python indices count Unicode characters; textarea indices count UTF-16.
      const characters = [...S.version.text];
      const start = window.ChronovaText.normalize(characters.slice(0, occurrence.start).join("")).length;
      const end = window.ChronovaText.normalize(characters.slice(0, occurrence.end).join("")).length;
      $("#text-editor").focus();
      $("#text-editor").setSelectionRange(start, end);
      const lineHeight = parseFloat(getComputedStyle($("#text-editor")).lineHeight);
      $("#text-editor").scrollTop = Math.max(0, characters.slice(0, occurrence.start).filter(c => c === "\n").length * lineHeight - 40);
      syncScroll();
    }
  }
  async function save() {
    if (!S.dirty || S.loading || S.saving) return;
    const description = $("#version-note").value.trim() || (S.file.kind === "image" ? "Picture edit" : "Text edit");
    const previousDraftKey = draftKey();
    S.saving = true;
    controls();
    $("#app-status").textContent = "Saving your edit…";
    try {
      // Saving an old picture automatically starts another timeline, keeping
      // later edits intact without forcing the user through branch setup.
      if (S.branch.head !== S.version.id) {
        let number = 1;
        while (S.file.branches.some(b => b.name === "Another edit " + number)) number++;
        const name = "Another edit " + number;
        const result = await api("/files/" + S.file.id + "/branches", {version_id: S.version.id, name});
        S.branch = {id: result.branch_id, name, head: S.version.id};
        S.file.branches.push(S.branch);
        renderSelectors();
        renderTimeline();
      }
      const data = {branch_id: S.branch.id, base_version: S.version.id, message: description || "Saved changes"};
      if (S.file.kind === "text") data.text = window.ChronovaText.applyDraft(S.version.text, $("#text-editor").value);
      else data.image = image.png();
      const result = await api("/files/" + S.file.id + "/versions", data);
      S.drafts.delete(previousDraftKey);
      S.dirty = false;
      S.saving = false;
      await navigate(S.file.id, S.branch.id, result.version_id, false);
      toast("Saved. You can come back to this version anytime.");
    } finally { S.saving = false; controls(); }
  }
  async function branch() {
    if (!S.file || S.loading || S.saving) return;
    const name = await ask("Try another edit", "Start a different edit from this version. Your existing pictures and current draft are kept.",
      "Give this edit a name", "Start edit", "", true, 48);
    if (name === null) return;
    const result = await api("/files/" + S.file.id + "/branches", {version_id: S.version.id, name});
    stash();
    S.file = await api("/files/" + S.file.id);
    S.branch = S.file.branches.find(b => b.id === result.branch_id);
    renderSelectors();
    renderTimeline();
    $("#workspace-options").open = false;
    toast("Switched to " + name + ". Your other edits are kept.");
  }
  async function restore() {
    if (S.loading || S.saving || !S.version) return;
    const fileId = S.file.id, branchId = S.branch.id;
    stash();
    S.saving = true;
    controls();
    try {
      const result = await api("/files/" + fileId + "/restore", {
        branch_id: branchId, version_id: S.version.id, expected_head: S.branch.head,
        message: "Restored " + versionLabel(S.version.id)});
      S.saving = false;
      await navigate(fileId, branchId, result.version_id, false);
      toast("This is now the latest version. Your other versions are still kept.");
    } finally { S.saving = false; controls(); }
  }
  async function showView(view) {
    S.view = view;
    $("#workspace-options").open = false;
    $("#more-tools").open = false;
    $("#structure-toggle").hidden = view !== "editor";
    for (const name of ["editor", "compare", "analytics", "learn"]) $("#" + name + "-view").hidden = view !== name;
    $$("[data-view]").forEach(button => {
      button.classList.toggle("active", button.dataset.view === view);
      if (button.hasAttribute("role")) button.setAttribute("aria-selected", String(button.dataset.view === view));
    });
    if (view === "analytics" && S.file) await analytics();
    if (view === "compare" && S.file) await compare();
    if (view === "editor") { image.resize(); tree.fit(); }
  }
  async function compare() {
    if (!S.file) return;
    const fileId = S.file.id, revision = S.draftRevision;
    const photo = S.file.kind === "image";
    const a = photo ? String(S.file.versions[0].id) : $("#compare-a").value;
    const b = photo ? String(S.version.id) : $("#compare-b").value;
    $("#comparison-controls").hidden = photo;
    $("#compare-guidance").textContent = photo ?
      "Original photo on the left. Your current edit on the right, including unsaved changes." :
      "Choose two saved versions of your text.";
    $("#comparison-result").textContent = "Comparing reconstructed versions…";
    const draft = photo && S.dirty;
    const result = draft ? await api("/compare-preview", {version_id: Number(a), image: image.png()}) :
      await api("/compare?a=" + a + "&b=" + b);
    if (fileId !== S.file.id || revision !== S.draftRevision ||
      (!photo && (a !== $("#compare-a").value || b !== $("#compare-b").value))) return;
    if (result.kind === "text") {
      $("#comparison-result").innerHTML = '<div class="comparison-stats"><span class="addition">+' + result.added +
        ' added lines</span><span class="deletion">−' + result.deleted + " removed lines</span><span>" + result.changed +
        ' changed rows</span></div><table class="diff-table"><thead><tr><th>' + versionLabel(a) + "</th><th>" + versionLabel(b) +
        "</th></tr></thead><tbody>" + result.rows.map(row => '<tr class="' + row.tag + '"><td><small>' +
          (row.left_line || "") + "</small>" + escapeHTML(row.left) + "</td><td><small>" + (row.right_line || "") +
          "</small>" + escapeHTML(row.right) + "</td></tr>").join("") + "</tbody></table>" +
        (result.newline_only ? '<p class="compare-note">Only line endings or a trailing newline differ. Stored text preserves those bytes.</p>' : "");
      return;
    }
    $("#comparison-result").innerHTML = '<div class="comparison-stats"><span>' + result.pixel_percent.toFixed(2) +
      '% of pixels changed</span><span>' + (draft ? "Showing your unsaved edit" : "Showing the selected saved photo") +
      '</span></div>' + (result.changed_pixels === 0 ?
        '<p class="no-diff-message">These photos match. Use Draw, B&amp;W or Brighten in Edit picture, then compare again.</p>' : "") +
      '<div class="image-compare-tabs"><button data-mode="side" class="active">Two photos</button>' +
      '<button data-mode="wipe">Sliding view</button><button data-mode="heat">Changed pixels</button></div><div id="image-comparison"></div>' +
      '<details class="compare-note"><summary>Comparison details</summary><p>' + result.changed_blocks + "/" + result.total_blocks + " blocks changed (" +
      result.block_percent.toFixed(1) + '%). Blocks use a 32 × 32 grid; quadtree boundaries may differ for odd dimensions. Different sizes align at the top left. Pixel percentage uses the union of both picture footprints.</p></details>';
    const render = mode => {
      $$(".image-compare-tabs button").forEach(button => button.classList.toggle("active", button.dataset.mode === mode));
      const target = $("#image-comparison");
      if (mode === "side") target.innerHTML = '<div class="compare-images"><figure><figcaption><strong>Original photo</strong><span>Before any edits</span>' +
        '</figcaption><img alt="Original photo" src="' + result.left + '"></figure><figure><figcaption><strong>Your edit</strong><span>' +
        (draft ? "Not saved yet" : "Selected saved version") + '</span></figcaption><img alt="Your current edit" src="' + result.right + '"></figure></div>';
      else if (mode === "wipe") {
        target.innerHTML = '<div class="wipe-wrapper"><img alt="Later version" src="' + result.right +
          '"><div class="wipe-layer"><img alt="Earlier version" src="' + result.left +
          '"></div><div class="wipe-marker"></div><span class="wipe-before-label">Original photo</span><span class="wipe-after-label">Your edit</span></div><input class="wipe-range" type="range" min="0" max="100" value="50" aria-label="Before and after position">';
        $(".wipe-range").oninput = event => {
          $(".wipe-layer").style.clipPath = "inset(0 " + (100 - event.target.value) + "% 0 0)";
          $(".wipe-marker").style.left = event.target.value + "%";
        };
      } else {
        target.innerHTML = '<div class="heatmap-wrapper"><img alt="Pixel difference heatmap" src="' + result.heatmap +
          '"><svg viewBox="0 0 ' + result.width + " " + result.height + '" aria-label="Modified comparison blocks">' +
          result.blocks.map(r => '<rect x="' + r.x + '" y="' + r.y + '" width="' + r.width + '" height="' + r.height + '"/>').join("") + "</svg></div>";
      }
    };
    $$(".image-compare-tabs button").forEach(button => button.onclick = () => render(button.dataset.mode));
    render("side");
  }
  async function analytics() {
    const fileId = S.file.id;
    const result = await api("/files/" + fileId + "/analytics");
    if (fileId !== S.file.id) return;
    $("#storage-actual").textContent = bytes(result.actual);
    $("#storage-baseline").textContent = bytes(result.full_copy);
    $("#storage-saving").textContent = Math.abs(result.saved_percent).toFixed(1) + "%";
    $("#storage-saving-label").textContent = result.saved_percent >= 0 ? "Storage saved" : "Additional storage";
    $("#storage-saving").style.color = result.saved_percent >= 0 ? "var(--olive)" : "var(--terra)";
    $("#storage-saving-note").textContent = result.saved_percent >= 0 ? "Including structure and metadata" : "Tree overhead exceeds sharing gains";
    $("#analytics-version-count").textContent = result.versions + " SAVED VERSIONS";
    const details = [["Original upload", bytes(result.original_size)], ["Unique chunks", result.unique_chunks],
      ["Chunks shared across versions", result.shared_chunks], ["Persistent nodes", result.nodes],
      ["Unique payload bytes", bytes(result.chunk_bytes)], ["Tree + ID + metadata overhead", bytes(result.overhead)],
      ["Version & branch metadata", bytes(result.metadata_bytes)], ["Stored previews", "0 B"]];
    $("#storage-details").innerHTML = details.map(([label, value]) => "<div><span>" + label + "</span><strong>" + value + "</strong></div>").join("");
    $("#measurement-description").textContent = result.measurement;
    $("#database-measurement").textContent = "Whole-workspace SQLite file: " + bytes(result.workspace_database_bytes) +
      ". Includes every file, page allocation and indexes; it is not attributed to this file. Original compressed image bytes are shown for reference only.";
    const width = 800, height = 210, pad = {x: 62, y: 16}, max = Math.max(1, ...result.series.flatMap(p => [p.persistent, p.full_copy])) * 1.12;
    const x = i => pad.x + i * (width - pad.x - 25) / Math.max(1, result.series.length - 1);
    const y = v => height - 32 - v / max * (height - 48);
    let markup = '<svg viewBox="0 0 800 210" role="img" aria-label="Logical storage bytes over saved versions">';
    for (let i = 0; i < 5; i++) {
      const value = max * i / 4, py = y(value);
      markup += '<line class="gridline" x1="62" y1="' + py + '" x2="775" y2="' + py + '"/><text x="50" y="' + (py + 3) + '" text-anchor="end">' + bytes(Math.round(value)) + "</text>";
    }
    for (const [key, color] of [["full_copy", "#a4a89c"], ["persistent", "#586747"]]) {
      markup += '<polyline points="' + result.series.map((p, i) => x(i) + "," + y(p[key])).join(" ") + '" stroke="' + color + '" stroke-width="2"/>';
      result.series.forEach((p, i) => markup += '<circle cx="' + x(i) + '" cy="' + y(p[key]) + '" r="3" fill="' + color + '"><title>' + versionLabel(p.version) + ": " + bytes(p[key]) + "</title></circle>");
    }
    result.series.forEach((p, i) => markup += '<text x="' + x(i) + '" y="203" text-anchor="middle">' + versionLabel(p.version) + "</text>");
    $("#storage-chart").innerHTML = markup + "</svg>";
  }
  $$("[data-view]").forEach(button => button.onclick = () => run(() => showView(button.dataset.view)));
  $("#help-button").onclick = () => run(() => showView("learn"));
  $("#save-button").onclick = () => run(save);
  $("#branch-button").onclick = () => run(branch);
  $("#restore-button").onclick = () => run(restore);
  $("#download-button").onclick = () => run(download);
  $("#branch-select").onchange = event => run(() => {
    $("#workspace-options").open = false;
    return navigate(S.file.id, Number(event.target.value));
  });
  $("#latest-button").onclick = () => run(() => navigate(S.file.id, S.branch.id));
  $("#timeline-slider").onchange = event => run(() => navigate(S.file.id, S.branch.id, ancestry()[Number(event.target.value)].id));
  $("#tree-against").onchange = $("#tree-depth").onchange = () => run(loadTree);
  $("#run-compare").onclick = () => run(compare);
  $("#compare-a").onchange = $("#compare-b").onchange = () => run(compare);
  $("#upload-button").onclick = () => $("#file-input").click();
  $("#upload-text").onclick = () => $("#text-file-input").click();
  const uploadFile = input => run(async () => {
    const file = input.files[0];
    if (!file) return;
    stash();
    $("#app-status").textContent = "Adding your file…";
    const data = new FormData();
    data.append("file", file);
    try {
      const result = await api("/files", data);
      await navigate(result.file_id, result.branch_id, result.version_id);
      toast("Added " + file.name + ". Your original is saved.");
    } finally { input.value = ""; }
  });
  $("#file-input").onchange = () => uploadFile($("#file-input"));
  $("#text-file-input").onchange = () => uploadFile($("#text-file-input"));
  function setStructure(open) {
    $("#structure-pane").hidden = $("#panel-resizer").hidden = !open;
    $("#structure-toggle").setAttribute("aria-expanded", String(open));
    $("#structure-toggle").textContent = open ? "Hide diagram" : "Show diagram";
    if (!open && S.file?.kind === "image") image.highlight(null);
    image.resize();
    tree.fit();
  }
  $("#collapse-panel").onclick = () => setStructure(false);
  $("#structure-toggle").onclick = () => run(async () => {
    setStructure($("#structure-pane").hidden);
    if (!$("#structure-pane").hidden) await updatePictureStructure();
  });
  $("#learn-show-tree").onclick = () => run(async () => {
    await showView("editor");
    setStructure(true);
    if (S.file?.kind === "image") await updatePictureStructure();
    else await loadTree();
  });
  $("#advanced-tree").ontoggle = () => { if ($("#advanced-tree").open) run(loadTree); };
  $("#quick-grayscale").onclick = () => image.filter("grayscale");
  $("#quick-brighten").onclick = () => {
    $("#brightness").value = 15;
    image.filter("adjust");
  };
  document.addEventListener("click", event => {
    for (const selector of ["#workspace-options", "#more-tools"]) {
      const details = $(selector);
      if (!details.contains(event.target)) details.open = false;
    }
  });
  document.addEventListener("keydown", event => {
    if (event.key === "Escape") {
      $("#workspace-options").open = $("#more-tools").open = false;
    }
  });
  const resizer = $("#panel-resizer");
  resizer.onpointerdown = event => {
    resizer.setPointerCapture(event.pointerId);
    const origin = {x: event.clientX, width: $("#structure-pane").clientWidth};
    resizer.onpointermove = move => {
      document.documentElement.style.setProperty("--panel-width", Math.max(290, Math.min(650, origin.width + origin.x - move.clientX)) + "px");
      $("#structure-pane").style.width = "var(--panel-width)";
    };
    resizer.onpointerup = () => { resizer.onpointermove = null; };
  };
  resizer.onkeydown = event => {
    if (["ArrowLeft", "ArrowRight"].includes(event.key)) {
      event.preventDefault();
      const width = $("#structure-pane").clientWidth + (event.key === "ArrowLeft" ? 20 : -20);
      $("#structure-pane").style.width = Math.max(290, Math.min(650, width)) + "px";
    }
  };
  document.addEventListener("keydown", event => {
    if ((event.ctrlKey || event.metaKey) && event.key.toLowerCase() === "s") {
      event.preventDefault();
      if (!$("#action-dialog").open) run(save);
    }
  });
  window.addEventListener("beforeunload", event => {
    if (S.dirty || S.drafts.size) { event.preventDefault(); event.returnValue = ""; }
  });
  run(async () => {
    await refreshFiles();
    if (S.files.length) await navigate((S.files.find(file => file.demo) || S.files.find(file => file.kind === "image") || S.files[0]).id);
    else {
      controls();
      $("#editor-state").textContent = "Add a picture to begin";
      $("#text-workspace").hidden = true;
      $("#image-workspace").hidden = false;
      $("#canvas-frame").hidden = true;
      $("#picture-empty").hidden = false;
    }
  });
})();
