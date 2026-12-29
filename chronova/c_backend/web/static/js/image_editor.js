const SHAPE_TOOLS = new Set([
  "line", "arrow", "rectangle", "rounded", "ellipse",
  "triangle", "diamond", "pentagon", "hexagon", "star",
]);

const TOOL_META = {
  crop:         ["Crop", "Drag a rectangle on the image to crop immediately"],
  move:         ["Move", "Drag active selection (or entire canvas) to reposition"],
  select:       ["Marquee", "Drag a rectangular selection box"],
  lasso:        ["Lasso", "Drag a freehand contour to select an area"],
  wand:         ["Magic Wand", "Click to select contiguous pixels within tolerance"],
  spray:        ["Spray", "Drag to airbrush speckled mist particles"],
  pencil:       ["Pencil", "Drag to draw crisp, hard-edged strokes"],
  brush:        ["Brush", "Drag to paint soft anti-aliased strokes"],
  eraser:       ["Eraser", "Drag to erase pixels to transparent"],
  fill:         ["Paint Bucket", "Click to flood-fill contiguous region within tolerance"],
  gradient:     ["Gradient", "Drag start to end to apply a linear color fade"],
  clone:        ["Clone Stamp", "Alt+Click to set sample source, then drag to stamp"],
  colorReplace: ["Color Replace", "Drag to recolor matching pixels preserving luminance"],
  drawing:      ["Drawing Tool", "Drag to draw selected shape (choose in Shapes menu)"],
  blur:         ["Blur", "Paint over areas to soften details"],
  sharpen:      ["Sharpen", "Paint over areas to crispen edges"],
  smudge:       ["Smudge", "Drag to smear and blend neighboring pixels"],
  sponge:       ["Sponge", "Drag to saturate colors (hold Alt to desaturate)"],
  dodge:        ["Dodge", "Drag to gently lighten highlights and tones"],
  burn:         ["Burn", "Drag to deepen shadows and darken tones"],
  redeye:       ["Red Eye", "Click or drag over red eyes to neutralize red glare"],
  spotHeal:     ["Spot Heal", "Click or drag to blend blemishes with surrounding pixels"],
  bloat:        ["Bloat", "Press or drag to push pixels outward radially"],
  pinch:        ["Pinch", "Press or drag to pull pixels inward radially"],
  picker:       ["Colorpicker", "Click anywhere on the canvas to sample main color"],
  text:         ["Text", "Click canvas to place text in the main color"],
  hand:         ["Hand", "Drag canvas to pan around when zoomed in"],
  zoom:         ["Zoom", "Click to zoom in (Alt+Click to zoom out)"],
  line:         ["Line", "Drag start to end to draw a straight line"],
  arrow:        ["Arrow", "Drag start to end to draw a directional arrow"],
  rectangle:    ["Rectangle", "Drag corner to corner to draw a rectangle"],
  rounded:      ["Rounded Box", "Drag to draw a rounded rectangle"],
  ellipse:      ["Circle / Oval", "Drag to draw an ellipse or circle"],
  triangle:     ["Triangle", "Drag to draw a triangle"],
  diamond:      ["Diamond", "Drag to draw a diamond"],
  pentagon:     ["Pentagon", "Drag to draw a 5-sided polygon"],
  hexagon:      ["Hexagon", "Drag to draw a 6-sided polygon"],
  star:         ["Star", "Drag to draw a 5-point star"],
};

function clampByte(v) { return v < 0 ? 0 : v > 255 ? 255 : Math.round(v); }

function hexToRgb(hex) {
  const clean = (hex || "#000000").replace("#", "");
  const n = parseInt(clean.length === 3
    ? clean.split("").map((c) => c + c).join("")
    : clean, 16) || 0;
  return [(n >> 16) & 255, (n >> 8) & 255, n & 255];
}

function rgbToHex(r, g, b) {
  return "#" + [r, g, b].map((c) => clampByte(c).toString(16).padStart(2, "0")).join("");
}

class ChronovaImageEditor {
  constructor(onChange, askText, notify) {
    this.onChange = onChange;
    this.askText = askText;
    this.notify = notify || (() => {});

    this.stage = document.getElementById("canvas-stage");
    this.frame = document.getElementById("canvas-frame");
    this.canvas = document.getElementById("image-canvas");
    this.overlay = document.getElementById("image-overlay");
    this.empty = document.getElementById("picture-empty");
    this.ctx = this.canvas.getContext("2d", { willReadFrequently: true });
    this.ink = this.overlay.getContext("2d");

    this.color = document.getElementById("brush-color");
    this.size = document.getElementById("brush-size");
    this.sizeLabel = document.getElementById("brush-size-value");
    this.opacity = document.getElementById("brush-opacity");
    this.opacityLabel = document.getElementById("brush-opacity-value");
    this.toleranceInput = document.getElementById("tool-tolerance");
    this.toleranceLabel = document.getElementById("tool-tolerance-value");
    this.shapesMenu = document.getElementById("shapes-menu");
    this.shapesSummary = document.getElementById("shapes-summary");
    this.shapeFilled = document.getElementById("shape-filled");
    this.toolNameEl = document.getElementById("img-tool-name");
    this.toolHintEl = document.getElementById("img-tool-hint");
    this.zoomLabel = document.getElementById("img-zoom-label");
    this.undoButton = document.getElementById("undo-button");
    this.redoButton = document.getElementById("redo-button");

    this.swatchButtons = [...document.querySelectorAll("#last-used-colors .cswatch")];
    this.recentColors = this.swatchButtons.map((b) => (b.dataset.color || "#000000").toLowerCase());

    this.tool = "brush";
    this.activeShape = "rectangle";
    this.active = false;
    this.dragging = false;
    this.panning = false;
    this.spaceDown = false;
    this.baseline = "";
    this.undo = [];
    this.redo = [];
    this.selection = null;
    this.selectionMask = null; // Uint8Array(W*H) when lasso or wand active
    this.lassoPoints = [];
    this.cloneSource = null;
    this.cloneAnchor = null;
    this.workCanvas = null;
    this.smudgeBuffer = null;
    this.replaceTarget = null;
    this.moveBuffer = null;
    this.moveOrigin = null;
    this.warpAnchor = null;
    this.warpSourceData = null;
    this.start = null;
    this.last = null;
    this.viewZoom = 1; // 1 = Fit

    this.bindControls();
    this.selectTool("brush");
  }

  bindControls() {
    document.querySelectorAll("#image-workspace [data-tool]").forEach((btn) => {
      btn.addEventListener("click", () => {
        const chosen = btn.dataset.tool;
        this.selectTool(chosen);
        if (this.shapesMenu && this.shapesMenu.contains(btn)) {
          this.shapesMenu.open = false;
        }
      });
    });

    if (this.color) {
      this.color.addEventListener("change", () => this.pushRecentColor(this.color.value));
    }
    this.swatchButtons.forEach((btn) => {
      btn.addEventListener("click", () => {
        if (this.color && btn.dataset.color) {
          this.color.value = btn.dataset.color;
          this.pushRecentColor(btn.dataset.color);
        }
      });
    });

    this.size?.addEventListener("input", () => {
      if (this.sizeLabel) this.sizeLabel.value = this.size.value;
    });
    this.opacity?.addEventListener("input", () => {
      if (this.opacityLabel) this.opacityLabel.value = `${this.opacity.value}%`;
    });
    this.toleranceInput?.addEventListener("input", () => {
      if (this.toleranceLabel) this.toleranceLabel.value = this.toleranceInput.value;
    });

    document.getElementById("img-zoom-out")?.addEventListener("click", () => this.setZoom(this.viewZoom * 0.78));
    document.getElementById("img-zoom-in")?.addEventListener("click", () => this.setZoom(this.viewZoom * 1.28));
    document.getElementById("img-zoom-fit")?.addEventListener("click", () => this.setZoom(1));

    this.stage?.addEventListener("wheel", (e) => {
      if (!this.active || (!e.ctrlKey && !e.metaKey && Math.abs(e.deltaY) < 4)) return;
      if (e.ctrlKey || e.metaKey) {
        e.preventDefault();
        this.setZoom(this.viewZoom * (e.deltaY < 0 ? 1.14 : 0.88));
      }
    }, { passive: false });

    this.undoButton?.addEventListener("click", () => this.step(this.undo, this.redo));
    this.redoButton?.addEventListener("click", () => this.step(this.redo, this.undo));
    document.getElementById("grayscale-button")?.addEventListener("click", () => {
      this.filter("grayscale");
      document.getElementById("more-tools")?.removeAttribute("open");
    });
    document.getElementById("adjust-button")?.addEventListener("click", () => {
      this.filter("adjust");
      document.getElementById("more-tools")?.removeAttribute("open");
    });
    document.getElementById("blur-button")?.addEventListener("click", () => {
      this.blurSelection();
      document.getElementById("more-tools")?.removeAttribute("open");
    });

    window.addEventListener("keydown", (e) => {
      if (!this.active) return;
      const tag = document.activeElement?.tagName;
      if (tag === "INPUT" || tag === "TEXTAREA") return;
      if (e.code === "Space") {
        this.spaceDown = true;
        this.setFrameCursor("grab");
      } else if (e.key === "Escape" && (this.selection || this.selectionMask)) {
        this.clearSelection();
      }
    });
    window.addEventListener("keyup", (e) => {
      if (e.code === "Space") {
        this.spaceDown = false;
        this.updateCursor();
      }
    });
    window.addEventListener("resize", () => this.resize());

    (this.frame || this.canvas).addEventListener("pointerdown", (e) => this.down(e));
    window.addEventListener("pointermove", (e) => this.move(e));
    window.addEventListener("pointerup", () => this.up());
  }

  selectTool(tool) {
    if (SHAPE_TOOLS.has(tool)) this.activeShape = tool;
    this.tool = tool;

    document.querySelectorAll("#image-workspace [data-tool]").forEach((b) => {
      const match = b.dataset.tool === tool ||
        (tool === "drawing" && b.dataset.tool === "drawing") ||
        (SHAPE_TOOLS.has(tool) && b.dataset.tool === "drawing");
      b.classList.toggle("active", match);
    });

    if (this.shapesMenu && this.shapesSummary) {
      const isShape = SHAPE_TOOLS.has(tool) || tool === "drawing";
      this.shapesMenu.classList.toggle("has-shape", isShape);
      const label = SHAPE_TOOLS.has(tool)
        ? (TOOL_META[tool]?.[0] || tool)
        : (tool === "drawing" ? (TOOL_META[this.activeShape]?.[0] || "Shape") : "Shapes");
      const span = this.shapesSummary.querySelector("span");
      if (span) span.textContent = label;
    }

    const meta = TOOL_META[tool] || [tool, ""];
    if (this.toolNameEl) this.toolNameEl.textContent = meta[0];
    if (this.toolHintEl) this.toolHintEl.textContent = meta[1];

    this.updateCursor();
    this.drawSelectionOverlay();
  }

  setFrameCursor(cur) {
    if (this.frame) this.frame.style.cursor = cur;
    if (this.canvas) this.canvas.style.cursor = cur;
    if (this.overlay) this.overlay.style.cursor = cur;
  }

  updateCursor() {
    if (this.spaceDown || this.tool === "hand") this.setFrameCursor("grab");
    else if (this.tool === "zoom") this.setFrameCursor("zoom-in");
    else if (this.tool === "move") this.setFrameCursor("move");
    else if (this.tool === "text") this.setFrameCursor("text");
    else this.setFrameCursor("crosshair");
  }

  pushRecentColor(hex) {
    if (!hex) return;
    const norm = hex.toLowerCase();
    const next = [norm, ...this.recentColors.filter((c) => c !== norm)].slice(0, 6);
    while (next.length < 6) next.push("#ffffff");
    this.recentColors = next;
    this.swatchButtons.forEach((btn, idx) => {
      const c = this.recentColors[idx];
      btn.dataset.color = c;
      btn.style.background = c;
      btn.title = `Last color: ${c}`;
    });
  }

  effectiveTool() {
    return this.tool === "drawing" ? this.activeShape : this.tool;
  }

  brushAlpha() {
    return Math.max(0.1, Math.min(1, Number(this.opacity?.value || 100) / 100));
  }

  brushSize() {
    return Math.max(1, Number(this.size?.value || 12));
  }

  tolerance() {
    return Math.max(2, Number(this.toleranceInput?.value || 28));
  }

  setZoom(next) {
    this.viewZoom = Math.max(0.25, Math.min(6, next));
    if (Math.abs(this.viewZoom - 1) < 0.04) this.viewZoom = 1;
    if (this.zoomLabel) {
      this.zoomLabel.textContent = this.viewZoom === 1 ? "Fit" : `${Math.round(this.viewZoom * 100)}%`;
    }
    this.resize();
  }

  load(url, draft) {
    this.active = Boolean(url || draft);
    if (this.empty) this.empty.hidden = this.active;
    if (this.frame) this.frame.hidden = !this.active;
    if (!this.active) {
      this.baseline = "";
      this.undo = [];
      this.redo = [];
      this.buttons();
      return Promise.resolve();
    }

    const draftUrl = typeof draft === "string" ? draft : draft?.data;
    const src = draftUrl || url;
    return new Promise((resolve) => {
      const img = new Image();
      img.onload = () => {
        this.canvas.width = img.naturalWidth || 960;
        this.canvas.height = img.naturalHeight || 620;
        this.overlay.width = this.canvas.width;
        this.overlay.height = this.canvas.height;
        this.ctx.clearRect(0, 0, this.canvas.width, this.canvas.height);
        this.ctx.drawImage(img, 0, 0);
        this.undo = [];
        this.redo = [];
        this.viewZoom = 1;
        if (this.zoomLabel) this.zoomLabel.textContent = "Fit";
        this.selection = null;
        this.selectionMask = null;
        this.cloneSource = null;
        this.ink.clearRect(0, 0, this.overlay.width, this.overlay.height);
        this.resize();
        if (draftUrl && url) {
          const clean = new Image();
          clean.onload = () => {
            const buf = document.createElement("canvas");
            buf.width = clean.naturalWidth;
            buf.height = clean.naturalHeight;
            buf.getContext("2d").drawImage(clean, 0, 0);
            this.baseline = buf.toDataURL("image/png");
            this.onChange(this.png() !== this.baseline);
            resolve();
          };
          clean.src = url;
        } else {
          this.baseline = this.png();
          this.onChange(false);
          resolve();
        }
        this.buttons();
      };
      img.onerror = () => resolve();
      img.src = src;
    });
  }

  resize() {
    if (!this.active || !this.canvas.width || !this.stage) return;
    const availW = Math.max(220, this.stage.clientWidth - 28);
    const availH = Math.max(180, this.stage.clientHeight - 28);
    const fitScale = Math.min(availW / this.canvas.width, availH / this.canvas.height, 1.8);
    const scale = fitScale * this.viewZoom;
    const w = `${Math.round(this.canvas.width * scale)}px`;
    const h = `${Math.round(this.canvas.height * scale)}px`;
    this.canvas.style.width = w;
    this.canvas.style.height = h;
    this.overlay.style.width = w;
    this.overlay.style.height = h;
    if (this.frame) {
      this.frame.style.width = w;
      this.frame.style.height = h;
    }
  }

  point(e) {
    const r = this.overlay.getBoundingClientRect();
    return {
      x: Math.round((e.clientX - r.left) * (this.canvas.width / (r.width || 1))),
      y: Math.round((e.clientY - r.top) * (this.canvas.height / (r.height || 1))),
    };
  }

  clampPoint(p) {
    return {
      x: Math.max(0, Math.min(this.canvas.width - 1, p.x)),
      y: Math.max(0, Math.min(this.canvas.height - 1, p.y)),
    };
  }

  clearSelection() {
    this.selection = null;
    this.selectionMask = null;
    this.lassoPoints = [];
    this.drawSelectionOverlay();
  }

  cloneCanvasCopy() {
    const c = document.createElement("canvas");
    c.width = this.canvas.width;
    c.height = this.canvas.height;
    c.getContext("2d").drawImage(this.canvas, 0, 0);
    return c;
  }

  down(e) {
    if (!this.active) return;

    if (this.spaceDown || e.button === 1 || this.tool === "hand") {
      this.panning = { sx: e.clientX, sy: e.clientY, sl: this.stage.scrollLeft, st: this.stage.scrollTop };
      this.setFrameCursor("grabbing");
      return;
    }

    const raw = this.point(e);
    const p = this.clampPoint(raw);
    const t = this.effectiveTool();

    if (t === "zoom") {
      const next = e.altKey || e.button === 2 ? this.viewZoom * 0.72 : this.viewZoom * 1.4;
      this.setZoom(next);
      return;
    }

    if (t === "picker") {
      const px = this.ctx.getImageData(p.x, p.y, 1, 1).data;
      const hex = rgbToHex(px[0], px[1], px[2]);
      if (this.color) this.color.value = hex;
      this.pushRecentColor(hex);
      this.notify(`Picked color ${hex}`);
      return;
    }

    if (t === "wand") {
      this.selectMagicWand(p.x, p.y);
      return;
    }

    if (t === "fill") {
      this.remember();
      this.pushRecentColor(this.color?.value);
      this.floodFill(p.x, p.y);
      this.changed();
      return;
    }

    if (t === "clone" && e.altKey) {
      this.cloneSource = { x: p.x, y: p.y };
      this.drawSelectionOverlay();
      this.notify(`Clone source set at (${p.x}, ${p.y})`);
      return;
    }

    if (t === "text") {
      this.askText((value) => {
        if (!value) return;
        this.remember();
        this.pushRecentColor(this.color?.value);
        this.ctx.save();
        this.ctx.globalAlpha = this.brushAlpha();
        this.ctx.fillStyle = this.color.value;
        this.ctx.font = `600 ${Math.max(16, this.brushSize() * 2)}px Georgia, serif`;
        this.ctx.fillText(value, p.x, p.y);
        this.ctx.restore();
        this.changed();
      });
      return;
    }

    if (t === "lasso") {
      this.dragging = true;
      this.lassoPoints = [p];
      this.start = p;
      this.last = p;
      return;
    }

    if (t === "crop" || t === "select" || t === "gradient" || SHAPE_TOOLS.has(t)) {
      this.dragging = true;
      this.start = p;
      this.last = p;
      return;
    }

    // Mutating drag tools
    if (t === "clone") {
      if (!this.cloneSource) {
        this.cloneSource = { x: p.x, y: p.y };
        this.drawSelectionOverlay();
        this.notify("Clone source initialized here; Alt+Click anytime to move source");
        return;
      }
      this.remember();
      this.workCanvas = this.cloneCanvasCopy();
      this.cloneAnchor = { sx: p.x, sy: p.y, cx: this.cloneSource.x, cy: this.cloneSource.y };
      this.dragging = true;
      this.start = p;
      this.last = p;
      this.applyCloneStroke(p, p);
      return;
    }

    if (t === "move") {
      this.remember();
      this.prepareMove(p);
      this.dragging = true;
      this.start = p;
      this.last = p;
      return;
    }

    if (t === "colorReplace") {
      this.remember();
      this.pushRecentColor(this.color?.value);
      const px = this.ctx.getImageData(p.x, p.y, 1, 1).data;
      this.replaceTarget = [px[0], px[1], px[2]];
      this.dragging = true;
      this.start = p;
      this.last = p;
      this.applyBrushPixelDab(p.x, p.y, "colorReplace");
      return;
    }

    if (t === "bloat" || t === "pinch") {
      this.remember();
      this.warpAnchor = { x: p.x, y: p.y };
      this.warpSourceData = this.ctx.getImageData(0, 0, this.canvas.width, this.canvas.height);
      this.dragging = true;
      this.start = p;
      this.last = p;
      this.applyWarp(t, p.x, p.y);
      return;
    }

    // Freehand painting & pixel retouch strokes
    this.remember();
    if (t === "brush" || t === "pencil" || t === "spray") this.pushRecentColor(this.color?.value);
    this.dragging = true;
    this.start = p;
    this.last = p;
    this.smudgeBuffer = null;

    if (t === "pencil" || t === "brush" || t === "eraser" || t === "spray") {
      this.paintSegment(t, p, p);
    } else {
      this.applyBrushPixelDab(p.x, p.y, t, 0, 0, e);
    }
  }

  move(e) {
    if (this.panning) {
      this.stage.scrollLeft = this.panning.sl - (e.clientX - this.panning.sx);
      this.stage.scrollTop = this.panning.st - (e.clientY - this.panning.sy);
      return;
    }
    if (!this.dragging) return;
    const p = this.clampPoint(this.point(e));
    const t = this.effectiveTool();

    if (t === "crop") {
      const box = this.box(this.start, p);
      this.drawSelectionOverlay();
      this.ink.save();
      this.ink.fillStyle = "rgba(24, 26, 24, 0.45)";
      this.ink.fillRect(0, 0, this.overlay.width, this.overlay.height);
      this.ink.clearRect(box.x, box.y, box.w, box.h);
      this.ink.strokeStyle = "#ffffff";
      this.ink.lineWidth = 2;
      this.ink.setLineDash([6, 4]);
      this.ink.strokeRect(box.x + 1, box.y + 1, box.w - 2, box.h - 2);
      if (box.w > 24 && box.h > 18) {
        this.ink.fillStyle = "#252826";
        this.ink.fillRect(box.x + 4, box.y + 4, 84, 20);
        this.ink.fillStyle = "#fff";
        this.ink.font = "600 11px sans-serif";
        this.ink.fillText(`${box.w} × ${box.h}`, box.x + 10, box.y + 18);
      }
      this.ink.restore();
      this.last = p;
      return;
    }

    if (t === "select") {
      const box = this.box(this.start, p);
      this.selection = box;
      this.selectionMask = null;
      this.drawSelectionOverlay();
      this.last = p;
      return;
    }

    if (t === "lasso") {
      const prev = this.lassoPoints[this.lassoPoints.length - 1];
      if (!prev || Math.hypot(p.x - prev.x, p.y - prev.y) >= 3) {
        this.lassoPoints.push(p);
      }
      this.ink.clearRect(0, 0, this.overlay.width, this.overlay.height);
      this.ink.save();
      this.ink.strokeStyle = "#536443";
      this.ink.lineWidth = 2;
      this.ink.setLineDash([6, 4]);
      this.ink.beginPath();
      this.lassoPoints.forEach((pt, i) => (i === 0 ? this.ink.moveTo(pt.x, pt.y) : this.ink.lineTo(pt.x, pt.y)));
      this.ink.stroke();
      this.ink.restore();
      this.last = p;
      return;
    }

    if (t === "gradient") {
      this.drawSelectionOverlay();
      this.ink.save();
      this.ink.strokeStyle = this.color.value;
      this.ink.lineWidth = 2;
      this.ink.beginPath();
      this.ink.moveTo(this.start.x, this.start.y);
      this.ink.lineTo(p.x, p.y);
      this.ink.stroke();
      this.ink.fillStyle = "#fff";
      this.ink.beginPath();
      this.ink.arc(this.start.x, this.start.y, 4, 0, Math.PI * 2);
      this.ink.arc(p.x, p.y, 4, 0, Math.PI * 2);
      this.ink.fill();
      this.ink.restore();
      this.last = p;
      return;
    }

    if (SHAPE_TOOLS.has(t)) {
      this.drawSelectionOverlay();
      this.drawShape(this.ink, t, this.start, p);
      this.last = p;
      return;
    }

    if (t === "move") {
      this.previewMove(p);
      this.last = p;
      return;
    }

    if (t === "clone") {
      this.applyCloneStroke(this.last, p);
      this.last = p;
      return;
    }

    if (t === "bloat" || t === "pinch") {
      this.warpAnchor = { x: p.x, y: p.y };
      this.applyWarp(t, p.x, p.y);
      this.last = p;
      return;
    }

    if (t === "pencil" || t === "brush" || t === "eraser" || t === "spray") {
      this.paintSegment(t, this.last, p);
      this.last = p;
      return;
    }

    // Interpolate dabs along drag for smooth retouching tools
    const dx = p.x - this.last.x;
    const dy = p.y - this.last.y;
    const dist = Math.hypot(dx, dy);
    const step = Math.max(2, Math.round(this.brushSize() * 0.25));
    const count = Math.max(1, Math.ceil(dist / step));
    for (let i = 1; i <= count; i++) {
      const ix = Math.round(this.last.x + (dx * i) / count);
      const iy = Math.round(this.last.y + (dy * i) / count);
      this.applyBrushPixelDab(ix, iy, t, dx / count, dy / count, e);
    }
    this.last = p;
  }

  up() {
    if (this.panning) {
      this.panning = false;
      this.updateCursor();
    }
    if (!this.dragging) return;
    this.dragging = false;

    const t = this.effectiveTool();
    const p = this.last || this.start;

    if (t === "crop") {
      const box = this.box(this.start, p);
      this.drawSelectionOverlay();
      if (box.w >= 4 && box.h >= 4) {
        this.remember();
        const cropped = document.createElement("canvas");
        cropped.width = box.w;
        cropped.height = box.h;
        cropped.getContext("2d").drawImage(this.canvas, box.x, box.y, box.w, box.h, 0, 0, box.w, box.h);
        this.canvas.width = box.w;
        this.canvas.height = box.h;
        this.overlay.width = box.w;
        this.overlay.height = box.h;
        this.ctx.drawImage(cropped, 0, 0);
        this.clearSelection();
        this.resize();
        this.changed();
        this.notify(`Cropped to ${box.w} × ${box.h}`);
      }
      return;
    }

    if (t === "select") {
      if (this.selection && (this.selection.w < 4 || this.selection.h < 4)) {
        this.clearSelection();
      }
      return;
    }

    if (t === "lasso") {
      this.finalizeLasso();
      return;
    }

    if (t === "gradient") {
      this.drawSelectionOverlay();
      if (Math.hypot(p.x - this.start.x, p.y - this.start.y) >= 3) {
        this.remember();
        this.pushRecentColor(this.color?.value);
        this.applyGradient(this.start, p);
        this.changed();
      }
      return;
    }

    if (SHAPE_TOOLS.has(t)) {
      this.drawSelectionOverlay();
      if (Math.hypot(p.x - this.start.x, p.y - this.start.y) >= 2) {
        this.remember();
        this.pushRecentColor(this.color?.value);
        this.drawShape(this.ctx, t, this.start, p);
        this.changed();
      }
      return;
    }

    if (t === "move") {
      this.commitMove(p);
      this.changed();
      return;
    }

    this.workCanvas = null;
    this.smudgeBuffer = null;
    this.replaceTarget = null;
    this.warpSourceData = null;
    this.changed();
  }

  paintSegment(tool, a, b) {
    this.ctx.save();
    if (tool === "spray") {
      const r = Math.max(8, this.brushSize() * 1.4);
      const dots = Math.max(18, Math.round(r * 1.6));
      this.ctx.fillStyle = this.color.value;
      this.ctx.globalAlpha = Math.max(0.15, this.brushAlpha() * 0.42);
      for (let i = 0; i < dots; i++) {
        const ang = Math.random() * Math.PI * 2;
        const rad = Math.sqrt(Math.random()) * r;
        const dx = b.x + Math.cos(ang) * rad;
        const dy = b.y + Math.sin(ang) * rad;
        this.ctx.fillRect(dx, dy, 1.8, 1.8);
      }
      this.ctx.restore();
      return;
    }
    if (tool === "eraser") {
      this.ctx.globalCompositeOperation = "destination-out";
      this.ctx.strokeStyle = "#000000";
      this.ctx.globalAlpha = this.brushAlpha();
      this.ctx.lineCap = "round";
      this.ctx.lineJoin = "round";
      this.ctx.lineWidth = this.brushSize();
    } else if (tool === "pencil") {
      this.ctx.strokeStyle = this.color.value;
      this.ctx.globalAlpha = this.brushAlpha();
      this.ctx.lineCap = "square";
      this.ctx.lineJoin = "miter";
      this.ctx.lineWidth = Math.max(1, Math.round(this.brushSize() * 0.5));
      this.ctx.imageSmoothingEnabled = false;
    } else {
      this.ctx.strokeStyle = this.color.value;
      this.ctx.globalAlpha = this.brushAlpha();
      this.ctx.lineCap = "round";
      this.ctx.lineJoin = "round";
      this.ctx.lineWidth = this.brushSize();
    }
    this.ctx.beginPath();
    this.ctx.moveTo(a.x, a.y);
    this.ctx.lineTo(b.x, b.y);
    if (a.x === b.x && a.y === b.y) this.ctx.lineTo(b.x + 0.01, b.y + 0.01);
    this.ctx.stroke();
    this.ctx.restore();
  }

  applyGradient(a, b) {
    const [r, g, bl] = hexToRgb(this.color.value);
    const alpha = this.brushAlpha();
    const grad = this.ctx.createLinearGradient(a.x, a.y, b.x, b.y);
    grad.addColorStop(0, `rgba(${r},${g},${bl},${alpha})`);
    grad.addColorStop(1, `rgba(${r},${g},${bl},0)`);
    this.ctx.save();
    this.clipSelectionIfAny(this.ctx);
    this.ctx.fillStyle = grad;
    this.ctx.fillRect(0, 0, this.canvas.width, this.canvas.height);
    this.ctx.restore();
  }

  applyCloneStroke(a, b) {
    if (!this.workCanvas || !this.cloneAnchor) return;
    const dx = b.x - a.x;
    const dy = b.y - a.y;
    const dist = Math.hypot(dx, dy);
    const radius = Math.max(4, this.brushSize() * 0.65);
    const step = Math.max(2, radius * 0.35);
    const count = Math.max(1, Math.ceil(dist / step));

    for (let i = 0; i <= count; i++) {
      const tx = a.x + (dx * i) / count;
      const ty = a.y + (dy * i) / count;
      const sx = this.cloneAnchor.cx + (tx - this.cloneAnchor.sx);
      const sy = this.cloneAnchor.cy + (ty - this.cloneAnchor.sy);
      this.ctx.save();
      this.ctx.globalAlpha = this.brushAlpha();
      this.ctx.beginPath();
      this.ctx.arc(tx, ty, radius, 0, Math.PI * 2);
      this.ctx.clip();
      this.ctx.drawImage(
        this.workCanvas,
        sx - radius, sy - radius, radius * 2, radius * 2,
        tx - radius, ty - radius, radius * 2, radius * 2,
      );
      this.ctx.restore();
    }
  }

  applyBrushPixelDab(cx, cy, mode, dx = 0, dy = 0, event = null) {
    const W = this.canvas.width;
    const H = this.canvas.height;
    const radius = Math.max(4, Math.round(this.brushSize() * 0.75));
    const pad = mode === "spotHeal" ? Math.round(radius * 1.45) : radius + 2;
    const x0 = Math.max(0, cx - pad);
    const y0 = Math.max(0, cy - pad);
    const x1 = Math.min(W - 1, cx + pad);
    const y1 = Math.min(H - 1, cy + pad);
    const bw = x1 - x0 + 1;
    const bh = y1 - y0 + 1;
    if (bw < 3 || bh < 3) return;

    const img = this.ctx.getImageData(x0, y0, bw, bh);
    const src = new Uint8ClampedArray(img.data);
    const dst = img.data;
    const alphaStrength = this.brushAlpha();

    // Precompute ring average for Spot Heal
    let healR = 0, healG = 0, healB = 0, healCount = 0;
    if (mode === "spotHeal") {
      const inner2 = (radius * 0.85) ** 2;
      const outer2 = (radius * 1.4) ** 2;
      for (let py = y0; py <= y1; py++) {
        for (let px = x0; px <= x1; px++) {
          const d2 = (px - cx) ** 2 + (py - cy) ** 2;
          if (d2 >= inner2 && d2 <= outer2) {
            const idx = ((py - y0) * bw + (px - x0)) * 4;
            healR += src[idx];
            healG += src[idx + 1];
            healB += src[idx + 2];
            healCount++;
          }
        }
      }
      if (healCount > 0) {
        healR /= healCount;
        healG /= healCount;
        healB /= healCount;
      }
    }

    // Initialize smudge carry buffer if needed
    if (mode === "smudge" && !this.smudgeBuffer) {
      this.smudgeBuffer = { r: radius, bw, bh, data: new Uint8ClampedArray(src) };
    }

    const [repR, repG, repB] = hexToRgb(this.color?.value || "#b86e4c");
    const tol2 = (this.tolerance() * 2.2) ** 2;
    const alt = Boolean(event?.altKey);

    for (let ly = 0; ly < bh; ly++) {
      const py = y0 + ly;
      for (let lx = 0; lx < bw; lx++) {
        const px = x0 + lx;
        const d = Math.hypot(px - cx, py - cy);
        if (d > radius) continue;

        const falloff = (1 - d / radius) * alphaStrength;
        const idx = (ly * bw + lx) * 4;
        const r = src[idx];
        const g = src[idx + 1];
        const b = src[idx + 2];
        const a = src[idx + 3];
        if (a === 0 && mode !== "smudge") continue;

        if (mode === "blur" || mode === "sharpen") {
          let sr = 0, sg = 0, sb = 0, cnt = 0;
          for (let oy = -1; oy <= 1; oy++) {
            const ny = Math.max(0, Math.min(bh - 1, ly + oy));
            for (let ox = -1; ox <= 1; ox++) {
              const nx = Math.max(0, Math.min(bw - 1, lx + ox));
              const nidx = (ny * bw + nx) * 4;
              sr += src[nidx]; sg += src[nidx + 1]; sb += src[nidx + 2];
              cnt++;
            }
          }
          const avgR = sr / cnt, avgG = sg / cnt, avgB = sb / cnt;
          if (mode === "blur") {
            const k = falloff * 0.72;
            dst[idx] = clampByte(r + (avgR - r) * k);
            dst[idx + 1] = clampByte(g + (avgG - g) * k);
            dst[idx + 2] = clampByte(b + (avgB - b) * k);
          } else {
            const k = falloff * 0.65;
            dst[idx] = clampByte(r + (r - avgR) * k);
            dst[idx + 1] = clampByte(g + (g - avgG) * k);
            dst[idx + 2] = clampByte(b + (b - avgB) * k);
          }
        } else if (mode === "dodge") {
          const boost = 1 + 0.16 * falloff;
          const lift = 6 * falloff;
          dst[idx] = clampByte(r * boost + lift);
          dst[idx + 1] = clampByte(g * boost + lift);
          dst[idx + 2] = clampByte(b * boost + lift);
        } else if (mode === "burn") {
          const factor = Math.max(0.45, 1 - 0.16 * falloff);
          dst[idx] = clampByte(r * factor);
          dst[idx + 1] = clampByte(g * factor);
          dst[idx + 2] = clampByte(b * factor);
        } else if (mode === "sponge") {
          const gray = 0.299 * r + 0.587 * g + 0.114 * b;
          const satDelta = (alt ? -0.35 : 0.35) * falloff;
          dst[idx] = clampByte(gray + (r - gray) * (1 + satDelta));
          dst[idx + 1] = clampByte(gray + (g - gray) * (1 + satDelta));
          dst[idx + 2] = clampByte(gray + (b - gray) * (1 + satDelta));
        } else if (mode === "redeye") {
          if (r > g * 1.28 && r > b * 1.28 && r > 45) {
            const targetR = (g + b) * 0.52;
            const k = Math.min(1, falloff * 0.9);
            dst[idx] = clampByte(r + (targetR - r) * k);
            dst[idx + 1] = clampByte(g * (1 - 0.08 * k));
            dst[idx + 2] = clampByte(b * (1 - 0.08 * k));
          }
        } else if (mode === "spotHeal" && healCount > 0) {
          const grain = ((px * 37 + py * 17) % 7 - 3) * 1.5;
          const k = falloff * 0.65;
          dst[idx] = clampByte(r + (healR + grain - r) * k);
          dst[idx + 1] = clampByte(g + (healG + grain - g) * k);
          dst[idx + 2] = clampByte(b + (healB + grain - b) * k);
        } else if (mode === "colorReplace" && this.replaceTarget) {
          const [tr, tg, tb] = this.replaceTarget;
          const cd2 = (r - tr) ** 2 + (g - tg) ** 2 + (b - tb) ** 2;
          if (cd2 <= tol2) {
            const srcLum = 0.299 * r + 0.587 * g + 0.114 * b;
            const repLum = Math.max(12, 0.299 * repR + 0.587 * repG + 0.114 * repB);
            const lumScale = Math.max(0.25, Math.min(2.2, srcLum / repLum));
            const k = falloff * (1 - cd2 / (tol2 * 1.1));
            dst[idx] = clampByte(r + (repR * lumScale - r) * k);
            dst[idx + 1] = clampByte(g + (repG * lumScale - g) * k);
            dst[idx + 2] = clampByte(b + (repB * lumScale - b) * k);
          }
        } else if (mode === "smudge") {
          // Simple smear from shifted previous position
          const sx = Math.max(0, Math.min(bw - 1, Math.round(lx - Math.sign(dx) * 2)));
          const sy = Math.max(0, Math.min(bh - 1, Math.round(ly - Math.sign(dy) * 2)));
          const sidx = (sy * bw + sx) * 4;
          const k = Math.min(0.82, falloff * 0.78);
          dst[idx] = clampByte(r + (src[sidx] - r) * k);
          dst[idx + 1] = clampByte(g + (src[sidx + 1] - g) * k);
          dst[idx + 2] = clampByte(b + (src[sidx + 2] - b) * k);
        }
      }
    }

    this.ctx.putImageData(img, x0, y0);
  }

  applyWarp(mode, cx, cy) {
    if (!this.warpSourceData) return;
    const W = this.canvas.width;
    const H = this.canvas.height;
    const radius = Math.max(16, this.brushSize() * 1.8);
    const x0 = Math.max(0, Math.floor(cx - radius));
    const y0 = Math.max(0, Math.floor(cy - radius));
    const x1 = Math.min(W - 1, Math.ceil(cx + radius));
    const y1 = Math.min(H - 1, Math.ceil(cy + radius));
    const bw = x1 - x0 + 1;
    const bh = y1 - y0 + 1;

    const src = this.warpSourceData.data;
    const out = this.ctx.getImageData(x0, y0, bw, bh);
    const dst = out.data;
    const strength = 0.35 + this.brushAlpha() * 0.45;
    const exp = mode === "bloat" ? 1 - 0.38 * strength : 1 + 0.58 * strength;

    for (let ly = 0; ly < bh; ly++) {
      const py = y0 + ly;
      const dy = py - cy;
      for (let lx = 0; lx < bw; lx++) {
        const px = x0 + lx;
        const dx = px - cx;
        const dist = Math.hypot(dx, dy);
        if (dist <= 0.001 || dist >= radius) continue;
        const norm = dist / radius;
        const mapped = Math.pow(norm, exp) * radius;
        const sx = Math.max(0, Math.min(W - 1, Math.round(cx + (dx / dist) * mapped)));
        const sy = Math.max(0, Math.min(H - 1, Math.round(cy + (dy / dist) * mapped)));
        const sidx = (sy * W + sx) * 4;
        const didx = (ly * bw + lx) * 4;
        dst[didx] = src[sidx];
        dst[didx + 1] = src[sidx + 1];
        dst[didx + 2] = src[sidx + 2];
        dst[didx + 3] = src[sidx + 3];
      }
    }
    this.ctx.putImageData(out, x0, y0);
  }

  floodFill(sx, sy) {
    const W = this.canvas.width;
    const H = this.canvas.height;
    const img = this.ctx.getImageData(0, 0, W, H);
    const data = img.data;
    const startIdx = (sy * W + sx) * 4;
    const tr = data[startIdx], tg = data[startIdx + 1], tb = data[startIdx + 2], ta = data[startIdx + 3];
    const [nr, ng, nb] = hexToRgb(this.color.value);
    const alpha = this.brushAlpha();
    const na = Math.round(255 * alpha);
    const tol = this.tolerance() * 2.2;

    if (Math.abs(tr - nr) < 3 && Math.abs(tg - ng) < 3 && Math.abs(tb - nb) < 3 && Math.abs(ta - na) < 5) return;

    const visited = new Uint8Array(W * H);
    const stack = [sx, sy];
    while (stack.length) {
      const y = stack.pop();
      const x = stack.pop();
      const p = y * W + x;
      if (visited[p]) continue;
      const idx = p * 4;
      const diff = Math.abs(data[idx] - tr) + Math.abs(data[idx + 1] - tg) + Math.abs(data[idx + 2] - tb) + Math.abs(data[idx + 3] - ta);
      if (diff > tol) continue;

      visited[p] = 1;
      data[idx] = clampByte(data[idx] + (nr - data[idx]) * alpha);
      data[idx + 1] = clampByte(data[idx + 1] + (ng - data[idx + 1]) * alpha);
      data[idx + 2] = clampByte(data[idx + 2] + (nb - data[idx + 2]) * alpha);
      data[idx + 3] = clampByte(Math.max(data[idx + 3], na));

      if (x > 0) stack.push(x - 1, y);
      if (x + 1 < W) stack.push(x + 1, y);
      if (y > 0) stack.push(x, y - 1);
      if (y + 1 < H) stack.push(x, y + 1);
    }
    this.ctx.putImageData(img, 0, 0);
  }

  selectMagicWand(sx, sy) {
    const W = this.canvas.width;
    const H = this.canvas.height;
    const data = this.ctx.getImageData(0, 0, W, H).data;
    const startIdx = (sy * W + sx) * 4;
    const tr = data[startIdx], tg = data[startIdx + 1], tb = data[startIdx + 2], ta = data[startIdx + 3];
    const tol = this.tolerance() * 2.4;

    const mask = new Uint8Array(W * H);
    const stack = [sx, sy];
    let minX = W, minY = H, maxX = -1, maxY = -1;
    let count = 0;

    while (stack.length) {
      const y = stack.pop();
      const x = stack.pop();
      const p = y * W + x;
      if (mask[p]) continue;
      const idx = p * 4;
      const diff = Math.abs(data[idx] - tr) + Math.abs(data[idx + 1] - tg) + Math.abs(data[idx + 2] - tb) + Math.abs(data[idx + 3] - ta);
      if (diff > tol) continue;

      mask[p] = 1;
      count++;
      if (x < minX) minX = x;
      if (x > maxX) maxX = x;
      if (y < minY) minY = y;
      if (y > maxY) maxY = y;

      if (x > 0) stack.push(x - 1, y);
      if (x + 1 < W) stack.push(x + 1, y);
      if (y > 0) stack.push(x, y - 1);
      if (y + 1 < H) stack.push(x, y + 1);
    }

    if (count < 4) {
      this.clearSelection();
      return;
    }
    this.selectionMask = mask;
    this.selection = { x: minX, y: minY, w: maxX - minX + 1, h: maxY - minY + 1 };
    this.drawSelectionOverlay();
    this.notify(`Selected ${count} pixels`);
  }

  finalizeLasso() {
    if (this.lassoPoints.length < 3) {
      this.clearSelection();
      return;
    }
    const W = this.canvas.width;
    const H = this.canvas.height;
    const temp = document.createElement("canvas");
    temp.width = W;
    temp.height = H;
    const tctx = temp.getContext("2d");
    tctx.fillStyle = "#ffffff";
    tctx.beginPath();
    this.lassoPoints.forEach((pt, i) => (i === 0 ? tctx.moveTo(pt.x, pt.y) : tctx.lineTo(pt.x, pt.y)));
    tctx.closePath();
    tctx.fill();

    const data = tctx.getImageData(0, 0, W, H).data;
    const mask = new Uint8Array(W * H);
    let minX = W, minY = H, maxX = -1, maxY = -1;
    let count = 0;
    for (let y = 0; y < H; y++) {
      for (let x = 0; x < W; x++) {
        const p = y * W + x;
        if (data[p * 4 + 3] > 128) {
          mask[p] = 1;
          count++;
          if (x < minX) minX = x;
          if (x > maxX) maxX = x;
          if (y < minY) minY = y;
          if (y > maxY) maxY = y;
        }
      }
    }
    if (count < 8) {
      this.clearSelection();
      return;
    }
    this.selectionMask = mask;
    this.selection = { x: minX, y: minY, w: maxX - minX + 1, h: maxY - minY + 1 };
    this.drawSelectionOverlay();
  }

  prepareMove(startPoint) {
    const W = this.canvas.width;
    const H = this.canvas.height;
    this.moveOrigin = startPoint;

    const cutCanvas = document.createElement("canvas");
    cutCanvas.width = W;
    cutCanvas.height = H;
    const cctx = cutCanvas.getContext("2d");

    if (this.selection) {
      if (this.selectionMask) {
        const full = this.ctx.getImageData(0, 0, W, H);
        const cut = cctx.createImageData(W, H);
        for (let i = 0; i < this.selectionMask.length; i++) {
          if (!this.selectionMask[i]) continue;
          const idx = i * 4;
          cut.data[idx] = full.data[idx];
          cut.data[idx + 1] = full.data[idx + 1];
          cut.data[idx + 2] = full.data[idx + 2];
          cut.data[idx + 3] = full.data[idx + 3];
          full.data[idx + 3] = 0;
        }
        cctx.putImageData(cut, 0, 0);
        this.ctx.putImageData(full, 0, 0);
      } else {
        const { x, y, w, h } = this.selection;
        cctx.drawImage(this.canvas, x, y, w, h, x, y, w, h);
        this.ctx.clearRect(x, y, w, h);
      }
    } else {
      cctx.drawImage(this.canvas, 0, 0);
      this.ctx.clearRect(0, 0, W, H);
    }

    this.workCanvas = this.cloneCanvasCopy(); // untouched remainder
    this.moveBuffer = cutCanvas;
  }

  previewMove(p) {
    if (!this.moveBuffer || !this.workCanvas || !this.moveOrigin) return;
    const dx = p.x - this.moveOrigin.x;
    const dy = p.y - this.moveOrigin.y;
    this.ctx.clearRect(0, 0, this.canvas.width, this.canvas.height);
    this.ctx.drawImage(this.workCanvas, 0, 0);
    this.ctx.drawImage(this.moveBuffer, dx, dy);
  }

  commitMove(p) {
    if (!this.moveBuffer || !this.workCanvas || !this.moveOrigin) return;
    this.previewMove(p);
    const dx = p.x - this.moveOrigin.x;
    const dy = p.y - this.moveOrigin.y;
    if (this.selection) {
      this.selection = {
        x: Math.max(0, Math.min(this.canvas.width - 1, this.selection.x + dx)),
        y: Math.max(0, Math.min(this.canvas.height - 1, this.selection.y + dy)),
        w: this.selection.w,
        h: this.selection.h,
      };
      this.selectionMask = null; // simplify after move commit
    }
    this.moveBuffer = null;
    this.workCanvas = null;
    this.moveOrigin = null;
    this.drawSelectionOverlay();
  }

  drawSelectionOverlay() {
    this.ink.clearRect(0, 0, this.overlay.width, this.overlay.height);

    if (this.selectionMask) {
      const W = this.overlay.width;
      const H = this.overlay.height;
      const over = this.ink.createImageData(W, H);
      const d = over.data;
      for (let y = 0; y < H; y++) {
        for (let x = 0; x < W; x++) {
          const p = y * W + x;
          if (!this.selectionMask[p]) continue;
          const border = x === 0 || x === W - 1 || y === 0 || y === H - 1 ||
            !this.selectionMask[p - 1] || !this.selectionMask[p + 1] ||
            !this.selectionMask[p - W] || !this.selectionMask[p + W];
          const idx = p * 4;
          if (border) {
            const checker = ((x + y) >> 2) & 1;
            d[idx] = checker ? 255 : 40;
            d[idx + 1] = checker ? 255 : 50;
            d[idx + 2] = checker ? 255 : 40;
            d[idx + 3] = 225;
          } else {
            d[idx] = 83;
            d[idx + 1] = 100;
            d[idx + 2] = 67;
            d[idx + 3] = 32;
          }
        }
      }
      this.ink.putImageData(over, 0, 0);
    } else if (this.selection) {
      this.ink.save();
      this.ink.strokeStyle = "#536443";
      this.ink.lineWidth = 2;
      this.ink.setLineDash([7, 5]);
      this.ink.strokeRect(this.selection.x, this.selection.y, this.selection.w, this.selection.h);
      this.ink.restore();
    }

    if (this.cloneSource && this.effectiveTool() === "clone") {
      const { x, y } = this.cloneSource;
      this.ink.save();
      this.ink.strokeStyle = "#b86e4c";
      this.ink.lineWidth = 1.6;
      this.ink.beginPath();
      this.ink.arc(x, y, 7, 0, Math.PI * 2);
      this.ink.moveTo(x - 11, y); this.ink.lineTo(x + 11, y);
      this.ink.moveTo(x, y - 11); this.ink.lineTo(x, y + 11);
      this.ink.stroke();
      this.ink.restore();
    }
  }

  clipSelectionIfAny(target) {
    if (!this.selection) return;
    target.beginPath();
    target.rect(this.selection.x, this.selection.y, this.selection.w, this.selection.h);
    target.clip();
  }

  drawShape(target, kind, a, b) {
    const filled = Boolean(this.shapeFilled?.checked);
    const left = Math.min(a.x, b.x);
    const top = Math.min(a.y, b.y);
    const w = Math.abs(b.x - a.x);
    const h = Math.abs(b.y - a.y);
    const cx = left + w / 2;
    const cy = top + h / 2;

    target.save();
    target.strokeStyle = this.color.value;
    target.fillStyle = this.color.value;
    target.globalAlpha = this.brushAlpha();
    target.lineWidth = Math.max(2, Math.round(this.brushSize() / 3));
    target.lineJoin = "round";
    target.lineCap = "round";

    const commit = () => {
      if (filled && kind !== "line" && kind !== "arrow") target.fill();
      target.stroke();
    };

    const drawPoly = (sides, startAngle = -Math.PI / 2) => {
      target.beginPath();
      for (let i = 0; i < sides; i++) {
        const ang = startAngle + (i * Math.PI * 2) / sides;
        const px = cx + Math.cos(ang) * (w / 2);
        const py = cy + Math.sin(ang) * (h / 2);
        if (i === 0) target.moveTo(px, py);
        else target.lineTo(px, py);
      }
      target.closePath();
      commit();
    };

    if (kind === "line") {
      target.beginPath();
      target.moveTo(a.x, a.y);
      target.lineTo(b.x, b.y);
      target.stroke();
    } else if (kind === "arrow") {
      const ang = Math.atan2(b.y - a.y, b.x - a.x);
      const head = Math.max(12, target.lineWidth * 3.4);
      target.beginPath();
      target.moveTo(a.x, a.y);
      target.lineTo(b.x, b.y);
      target.moveTo(b.x - head * Math.cos(ang - Math.PI / 6), b.y - head * Math.sin(ang - Math.PI / 6));
      target.lineTo(b.x, b.y);
      target.lineTo(b.x - head * Math.cos(ang + Math.PI / 6), b.y - head * Math.sin(ang + Math.PI / 6));
      target.stroke();
    } else if (kind === "rectangle") {
      target.beginPath();
      target.rect(left, top, w, h);
      commit();
    } else if (kind === "rounded") {
      const rad = Math.min(24, w * 0.22, h * 0.22);
      target.beginPath();
      target.roundRect(left, top, w, h, rad);
      commit();
    } else if (kind === "ellipse") {
      target.beginPath();
      target.ellipse(cx, cy, Math.max(1, w / 2), Math.max(1, h / 2), 0, 0, Math.PI * 2);
      commit();
    } else if (kind === "triangle") {
      target.beginPath();
      target.moveTo(cx, top);
      target.lineTo(left + w, top + h);
      target.lineTo(left, top + h);
      target.closePath();
      commit();
    } else if (kind === "diamond") {
      drawPoly(4, -Math.PI / 2);
    } else if (kind === "pentagon") {
      drawPoly(5, -Math.PI / 2);
    } else if (kind === "hexagon") {
      drawPoly(6, -Math.PI / 2);
    } else if (kind === "star") {
      target.beginPath();
      const spikes = 5;
      for (let i = 0; i < spikes * 2; i++) {
        const ang = -Math.PI / 2 + (i * Math.PI) / spikes;
        const rScale = i % 2 === 0 ? 1 : 0.44;
        const px = cx + Math.cos(ang) * (w / 2) * rScale;
        const py = cy + Math.sin(ang) * (h / 2) * rScale;
        if (i === 0) target.moveTo(px, py);
        else target.lineTo(px, py);
      }
      target.closePath();
      commit();
    }
    target.restore();
  }

  filter(kind) {
    if (!this.active) return;
    this.remember();
    const box = this.selection || { x: 0, y: 0, w: this.canvas.width, h: this.canvas.height };
    const W = this.canvas.width;
    const frame = this.ctx.getImageData(box.x, box.y, box.w, box.h);
    const d = frame.data;
    const bright = Number(document.getElementById("brightness")?.value || (kind === "adjust" ? 18 : 0));
    const cont = Number(document.getElementById("contrast")?.value || 0);
    const factor = (259 * (cont + 255)) / (255 * (259 - cont));

    for (let ly = 0; ly < box.h; ly++) {
      for (let lx = 0; lx < box.w; lx++) {
        if (this.selectionMask && !this.selectionMask[(box.y + ly) * W + (box.x + lx)]) continue;
        const i = (ly * box.w + lx) * 4;
        if (kind === "grayscale") {
          const g = Math.round(0.299 * d[i] + 0.587 * d[i + 1] + 0.114 * d[i + 2]);
          d[i] = d[i + 1] = d[i + 2] = g;
        } else {
          for (let c = 0; c < 3; c++) {
            const v = factor * (d[i + c] + bright - 128) + 128;
            d[i + c] = clampByte(v);
          }
        }
      }
    }
    this.ctx.putImageData(frame, box.x, box.y);
    this.changed();
  }

  blurSelection() {
    if (!this.active) return;
    const box = this.selection || {
      x: Math.round(this.canvas.width * 0.2),
      y: Math.round(this.canvas.height * 0.2),
      w: Math.round(this.canvas.width * 0.6),
      h: Math.round(this.canvas.height * 0.6),
    };
    this.remember();
    const copy = document.createElement("canvas");
    copy.width = box.w;
    copy.height = box.h;
    const c = copy.getContext("2d");
    c.filter = "blur(8px)";
    c.drawImage(this.canvas, box.x, box.y, box.w, box.h, 0, 0, box.w, box.h);
    this.ctx.drawImage(copy, box.x, box.y);
    this.changed();
  }

  highlight(rect) {
    this.drawSelectionOverlay();
    const rw = rect ? (rect.w ?? rect.width) : 0;
    const rh = rect ? (rect.h ?? rect.height) : 0;
    if (!rect || !rw || !rh) return;
    this.ink.save();
    this.ink.fillStyle = "rgba(83, 100, 67, 0.22)";
    this.ink.strokeStyle = "#536443";
    this.ink.lineWidth = 2;
    this.ink.fillRect(rect.x, rect.y, rw, rh);
    this.ink.strokeRect(rect.x, rect.y, rw, rh);
    this.ink.restore();
  }

  snapshot() {
    return {
      w: this.canvas.width,
      h: this.canvas.height,
      img: this.ctx.getImageData(0, 0, this.canvas.width, this.canvas.height),
    };
  }

  restoreSnapshot(snap) {
    if (!snap) return;
    if (this.canvas.width !== snap.w || this.canvas.height !== snap.h) {
      this.canvas.width = snap.w;
      this.canvas.height = snap.h;
      this.overlay.width = snap.w;
      this.overlay.height = snap.h;
      this.resize();
    }
    this.ctx.putImageData(snap.img, 0, 0);
  }

  remember() {
    this.undo.push(this.snapshot());
    if (this.undo.length > 24) this.undo.shift();
    this.redo = [];
    this.buttons();
  }

  step(from, to) {
    if (!from.length) return;
    to.push(this.snapshot());
    this.restoreSnapshot(from.pop());
    this.changed();
    this.buttons();
  }

  buttons() {
    if (this.undoButton) this.undoButton.disabled = !this.undo.length;
    if (this.redoButton) this.redoButton.disabled = !this.redo.length;
  }

  box(a, b) {
    return { x: Math.min(a.x, b.x), y: Math.min(a.y, b.y), w: Math.abs(b.x - a.x), h: Math.abs(b.y - a.y) };
  }

  changed() {
    this.onChange(this.png() !== this.baseline);
  }

  draft() {
    return this.active ? { data: this.canvas.toDataURL("image/png") } : null;
  }

  png() {
    return this.active ? this.canvas.toDataURL("image/png") : "";
  }
}

window.ChronovaImageEditor = ChronovaImageEditor;
