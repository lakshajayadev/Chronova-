/* Node occurrences come from the API. Shared IDs identify actual stored nodes. */
window.ChronovaTree = class {
  constructor(inspect, highlight) {
    this.svg = document.querySelector("#tree-svg");
    this.inspect = inspect;
    this.highlight = highlight;
    this.collapsed = new Set();
    this.camera = {x: 0, y: 0, scale: 1};
    this.data = [];
    this.svg.addEventListener("wheel", event => {
      event.preventDefault();
      const box = this.svg.getBoundingClientRect();
      this.zoom(event.deltaY < 0 ? 1.12 : .89, event.clientX - box.left, event.clientY - box.top);
    }, {passive: false});
    this.svg.addEventListener("pointerdown", event => {
      if (event.target.closest(".tree-node")) return;
      this.drag = {x: event.clientX, y: event.clientY, cx: this.camera.x, cy: this.camera.y};
      this.svg.setPointerCapture(event.pointerId);
    });
    this.svg.addEventListener("pointermove", event => {
      if (!this.drag) return;
      this.camera.x = this.drag.cx + event.clientX - this.drag.x;
      this.camera.y = this.drag.cy + event.clientY - this.drag.y;
      this.transform();
    });
    this.svg.addEventListener("pointerup", () => this.drag = null);
    this.svg.addEventListener("pointercancel", () => this.drag = null);
    document.querySelector("#zoom-in").onclick = () => this.zoom(1.25);
    document.querySelector("#zoom-out").onclick = () => this.zoom(.8);
    document.querySelector("#tree-fit").onclick = () => this.fit();
    new ResizeObserver(() => this.fit()).observe(document.querySelector("#tree-container"));
  }
  element(tag, attrs = {}, text) {
    const item = document.createElementNS("http://www.w3.org/2000/svg", tag);
    for (const [key, value] of Object.entries(attrs)) item.setAttribute(key, value);
    if (text !== undefined) item.textContent = text;
    return item;
  }
  set(data) {
    this.data = data;
    this.collapsed.clear();
    this.render();
  }
  render() {
    this.svg.replaceChildren();
    this.group = this.element("g");
    this.svg.append(this.group);
    const visible = this.data.filter(n => ![...this.collapsed].some(path => n.path.startsWith(path + ".")));
    const byPath = new Map(visible.map(n => [n.path, {...n, descendants: []}]));
    for (const node of byPath.values()) byPath.get(node.parent)?.descendants.push(node);
    let cursor = 0;
    const place = node => {
      if (!node.descendants.length) node.px = cursor++ * 82;
      else {
        node.descendants.forEach(place);
        node.px = (node.descendants[0].px + node.descendants.at(-1).px) / 2;
      }
      node.py = 26 + node.depth * 65;
    };
    if (byPath.has("r")) place(byPath.get("r"));
    this.bounds = {width: Math.max(100, cursor * 82), height: 65 + Math.max(0, ...visible.map(n => n.depth)) * 65};
    for (const node of byPath.values()) {
      const parent = byPath.get(node.parent);
      if (parent) this.group.append(this.element("path", {class: "tree-edge",
        d: "M" + parent.px + "," + (parent.py + 13) + " C" + parent.px + "," + (parent.py + 38) + " " + node.px + "," + (node.py - 30) + " " + node.px + "," + (node.py - 13)}));
    }
    for (const node of byPath.values()) {
      const group = this.element("g", {class: "tree-node " + (node.shared ? "shared" : ""),
        transform: "translate(" + node.px + "," + node.py + ")", tabindex: "0", role: "button",
        "aria-label": node.type + " " + node.id.slice(0, 7) + ", " + (node.shared ? "shared" : "new to version")});
      group.append(this.element("rect", {x: -33, y: -15, width: 66, height: 32}));
      group.append(this.element("text", {x: 0, y: -2, "text-anchor": "middle"}, node.id.slice(0, 6)));
      const subtitle = node.length !== undefined ? node.length + " chars" : node.width + "×" + node.height;
      group.append(this.element("text", {class: "node-subtitle", x: 0, y: 10, "text-anchor": "middle"},
        (this.collapsed.has(node.path) || node.collapsed ? "+ " : "") + subtitle));
      group.append(this.element("title", {}, node.id + "\n" + node.type + "\nClick: inspect · Double-click: collapse/expand"));
      group.onclick = () => {
        this.svg.querySelectorAll(".selected").forEach(n => n.classList.remove("selected"));
        group.classList.add("selected");
        this.inspect(node);
      };
      group.onkeydown = event => { if (event.key === "Enter") group.onclick(); };
      group.onmouseenter = () => this.highlight(node);
      group.onmouseleave = () => this.highlight(null);
      group.ondblclick = () => {
        if (!node.children.length) return;
        if (node.collapsed) {
          document.querySelector("#tree-depth").value = "12";
          document.querySelector("#tree-depth").dispatchEvent(new Event("change"));
          return;
        }
        if (this.collapsed.has(node.path)) this.collapsed.delete(node.path);
        else this.collapsed.add(node.path);
        this.render();
      };
      this.group.append(group);
    }
    document.querySelector("#tree-empty").hidden = !!visible.length;
    this.fit();
  }
  transform() {
    this.group?.setAttribute("transform", "translate(" + this.camera.x + "," + this.camera.y + ") scale(" + this.camera.scale + ")");
  }
  fit() {
    if (!this.bounds || !this.svg.clientWidth || !this.svg.clientHeight) return;
    const scale = Math.min(1.3, (this.svg.clientWidth - 30) / this.bounds.width, (this.svg.clientHeight - 25) / this.bounds.height);
    this.camera = {scale, x: (this.svg.clientWidth - (this.bounds.width - 82) * scale) / 2,
      y: Math.max(12, (this.svg.clientHeight - this.bounds.height * scale) / 2)};
    this.transform();
  }
  zoom(factor, x = this.svg.clientWidth / 2, y = this.svg.clientHeight / 2) {
    const before = this.camera.scale;
    const scale = Math.max(.05, Math.min(5, before * factor));
    this.camera.x = x - (x - this.camera.x) * scale / before;
    this.camera.y = y - (y - this.camera.y) * scale / before;
    this.camera.scale = scale;
    this.transform();
  }
};
