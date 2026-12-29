/* Canvas working copies and undo exist only in memory. Python quadtrees store
   saved history. The browser is never the primary version store. */
window.ChronovaImageEditor = class {
  constructor(onChange, askText, notify) {
    this.canvas = document.querySelector("#image-canvas");
    this.overlay = document.querySelector("#image-overlay");
    this.ctx = this.canvas.getContext("2d", {willReadFrequently: true});
    this.ink = this.overlay.getContext("2d");
    this.onChange = onChange;
    this.askText = askText;
    this.notify = notify;
    this.tool = "brush";
    this.undo = [];
    this.redo = [];
    this.selection = null;
    this.loadToken = 0;
    document.querySelectorAll("[data-tool]").forEach(button => {
      button.onclick = () => {
        this.tool = button.dataset.tool;
        document.querySelectorAll("[data-tool]").forEach(b => b.classList.toggle("active", b === button));
        const menu = button.closest("details");
        if (menu) menu.open = false;
      };
    });
    this.canvas.addEventListener("pointerdown", event => this.down(event));
    this.canvas.addEventListener("pointermove", event => this.move(event));
    this.canvas.addEventListener("pointerup", () => this.up());
    this.canvas.addEventListener("pointercancel", () => this.up());
    document.querySelector("#brush-size").oninput = event => {
      document.querySelector("#brush-size-value").value = event.target.value;
    };
    document.querySelector("#undo-button").onclick = () => this.history(-1);
    document.querySelector("#redo-button").onclick = () => this.history(1);
    document.querySelector("#grayscale-button").onclick = () => this.filter("grayscale");
    document.querySelector("#adjust-button").onclick = () => this.filter("adjust");
    document.querySelector("#blur-button").onclick = () => this.blur();
    new ResizeObserver(() => this.resize()).observe(document.querySelector("#canvas-stage"));
  }
  async load(url, draft) {
    const token = ++this.loadToken;
    const image = new Image();
    image.src = url;
    await image.decode();
    if (token !== this.loadToken) return;
    this.canvas.width = this.overlay.width = image.width;
    this.canvas.height = this.overlay.height = image.height;
    this.ctx.clearRect(0, 0, image.width, image.height);
    this.ctx.drawImage(image, 0, 0);
    this.baseline = this.snapshot();
    this.undo = [];
    this.redo = [];
    this.selection = null;
    document.querySelector("#canvas-frame").hidden = false;
    document.querySelector("#picture-empty").hidden = true;
    if (draft) {
      this.ctx.putImageData(draft.pixels, 0, 0);
      this.undo = draft.undo;
      this.redo = draft.redo;
    }
    this.resize();
    this.buttons();
    document.querySelector("#brightness").value = 0;
    document.querySelector("#contrast").value = 0;
  }
  draft() { return {pixels: this.snapshot(), undo: this.undo.slice(), redo: this.redo.slice()}; }
  snapshot() { return this.ctx.getImageData(0, 0, this.canvas.width, this.canvas.height); }
  png() { return this.canvas.toDataURL("image/png"); }
  resize() {
    if (!this.canvas.width) return;
    const stage = document.querySelector("#canvas-stage");
    if (!stage.clientWidth) return;
    const style = getComputedStyle(stage);
    const width = stage.clientWidth - parseFloat(style.paddingLeft) - parseFloat(style.paddingRight);
    const height = stage.clientHeight - parseFloat(style.paddingTop) - parseFloat(style.paddingBottom);
    const scale = Math.min(1, Math.max(1, width) / this.canvas.width,
      Math.max(1, height) / this.canvas.height);
    const frame = document.querySelector("#canvas-frame");
    frame.style.width = this.canvas.width * scale + "px";
    frame.style.height = this.canvas.height * scale + "px";
  }
  point(event) {
    const box = this.canvas.getBoundingClientRect();
    return {x: Math.max(0, Math.min(this.canvas.width, (event.clientX - box.left) * this.canvas.width / box.width)),
      y: Math.max(0, Math.min(this.canvas.height, (event.clientY - box.top) * this.canvas.height / box.height))};
  }
  remember() {
    this.undo.push(this.snapshot());
    const limit = Math.max(1, Math.min(20, Math.floor(32 * 1024 * 1024 / (this.canvas.width * this.canvas.height * 4))));
    if (this.undo.length > limit) this.undo.shift();
    this.redo = [];
    this.buttons();
  }
  buttons() {
    document.querySelector("#undo-button").disabled = !this.undo.length;
    document.querySelector("#redo-button").disabled = !this.redo.length;
  }
  changed() {
    const current = this.snapshot().data;
    const baseline = this.baseline?.data;
    let dirty = !baseline || baseline.length !== current.length;
    if (!dirty) {
      for (let i = 0; i < current.length; i++) {
        if (current[i] !== baseline[i]) { dirty = true; break; }
      }
    }
    this.onChange(dirty);
  }
  history(direction) {
    if (this.drawing) this.up();
    const source = direction < 0 ? this.undo : this.redo;
    const target = direction < 0 ? this.redo : this.undo;
    if (!source.length) return;
    target.push(this.snapshot());
    this.ctx.putImageData(source.pop(), 0, 0);
    this.selection = null;
    this.highlight(null);
    this.buttons();
    this.changed();
  }
  stroke(a, b) {
    const c = this.ctx;
    c.save();
    c.globalCompositeOperation = this.tool === "eraser" ? "destination-out" : "source-over";
    c.strokeStyle = document.querySelector("#brush-color").value;
    c.lineWidth = Number(document.querySelector("#brush-size").value);
    c.lineCap = c.lineJoin = "round";
    c.beginPath();
    c.moveTo(a.x, a.y);
    c.lineTo(b.x + .001, b.y + .001);
    c.stroke();
    c.restore();
  }
  down(event) {
    if (event.button !== 0) return;
    const point = this.point(event);
    if (this.tool === "text") {
      this.askText(value => {
        this.remember();
        this.ctx.fillStyle = document.querySelector("#brush-color").value;
        this.ctx.font = Math.max(14, Number(document.querySelector("#brush-size").value) * 2) + "px sans-serif";
        this.ctx.fillText(value, point.x, point.y);
        this.changed();
      });
      return;
    }
    this.canvas.setPointerCapture(event.pointerId);
    this.drawing = true;
    this.start = this.last = point;
    this.selection = null;
    this.highlight(null);
    if (this.tool !== "select") this.remember();
    if (["brush", "eraser"].includes(this.tool)) this.stroke(point, point);
    else if (this.tool !== "select") this.beforeShape = this.snapshot();
  }
  rectangle(point) {
    return {x: Math.round(Math.min(this.start.x, point.x)), y: Math.round(Math.min(this.start.y, point.y)),
      width: Math.round(Math.abs(point.x - this.start.x)), height: Math.round(Math.abs(point.y - this.start.y))};
  }
  move(event) {
    if (!this.drawing) return;
    const point = this.point(event);
    if (["brush", "eraser"].includes(this.tool)) this.stroke(this.last, point);
    else {
      const rect = this.rectangle(point);
      if (this.tool === "select") {
        this.selection = rect;
        this.highlight(rect);
      } else {
        this.ctx.putImageData(this.beforeShape, 0, 0);
        this.ctx.strokeStyle = document.querySelector("#brush-color").value;
        this.ctx.lineWidth = Number(document.querySelector("#brush-size").value);
        this.ctx.beginPath();
        if (this.tool === "rectangle") this.ctx.rect(rect.x, rect.y, rect.width, rect.height);
        else this.ctx.ellipse(rect.x + rect.width / 2, rect.y + rect.height / 2, rect.width / 2, rect.height / 2, 0, 0, Math.PI * 2);
        this.ctx.stroke();
      }
    }
    this.last = point;
  }
  up() {
    if (!this.drawing) return;
    this.drawing = false;
    this.beforeShape = null;
    if (this.tool !== "select") this.changed();
    else if (this.selection?.width && this.selection?.height) this.notify("Region selected. Choose Blur selection to soften it.");
  }
  highlight(rect) {
    this.ink.clearRect(0, 0, this.overlay.width, this.overlay.height);
    const region = rect || this.selection;
    if (!region) return;
    this.ink.fillStyle = "rgba(184,110,76,.12)";
    this.ink.strokeStyle = "#b86e4c";
    this.ink.lineWidth = Math.max(1, this.canvas.width / (this.canvas.clientWidth || this.canvas.width));
    this.ink.setLineDash([6, 4]);
    this.ink.fillRect(region.x, region.y, region.width, region.height);
    this.ink.strokeRect(region.x, region.y, region.width, region.height);
  }
  filter(mode) {
    this.remember();
    const image = this.snapshot(), d = image.data;
    const brightness = Number(document.querySelector("#brightness").value) * 2;
    const contrast = Number(document.querySelector("#contrast").value) * 2;
    const factor = (259 * (contrast + 255)) / (255 * (259 - contrast));
    for (let i = 0; i < d.length; i += 4) {
      if (mode === "grayscale") d[i] = d[i + 1] = d[i + 2] = Math.round(.2126 * d[i] + .7152 * d[i + 1] + .0722 * d[i + 2]);
      else for (let channel = 0; channel < 3; channel++) d[i + channel] = factor * (d[i + channel] - 128) + 128 + brightness;
    }
    this.ctx.putImageData(image, 0, 0);
    document.querySelector("#brightness").value = document.querySelector("#contrast").value = 0;
    this.changed();
  }
  blur() {
    const r = this.selection;
    if (!r?.width || !r?.height) return this.notify("Use the selection tool to mark a region first.");
    this.remember();
    const temporary = document.createElement("canvas");
    temporary.width = this.canvas.width;
    temporary.height = this.canvas.height;
    temporary.getContext("2d").drawImage(this.canvas, 0, 0);
    this.ctx.save();
    this.ctx.beginPath();
    this.ctx.rect(r.x, r.y, r.width, r.height);
    this.ctx.clip();
    this.ctx.clearRect(r.x, r.y, r.width, r.height);
    this.ctx.filter = "blur(4px)";
    this.ctx.drawImage(temporary, 0, 0);
    this.ctx.restore();
    this.changed();
  }
};
