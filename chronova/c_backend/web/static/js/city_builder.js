/* Interactive 3D WebGL City Builder backed 1:1 by a 512x512 (16x16 x 32x32) quadtree RGBA canvas. */
window.ChronovaCityBuilder = class {
  constructor(onChange, notify) {
    this.GRID = 16;
    this.TILE = 32;
    this.SIZE = 512;

    this.glCanvas = document.querySelector("#city-gl-canvas");
    this.canvas = document.querySelector("#city-quad-canvas"); /* Hidden 512x512 quadtree PNG source */
    this.ctx = this.canvas.getContext("2d", {willReadFrequently: true});
    this.stage = document.querySelector("#city-stage");

    this.onChange = onChange;
    this.notify = notify;
    this.activeTile = "house";
    this.showGrid = true;
    this.orbitMode = false;
    this.dusk = false;

    this.grid = Array.from({length: this.GRID}, () => Array(this.GRID).fill("grass"));
    this.undo = [];
    this.redo = [];
    this.painting = false;
    this.orbiting = false;
    this.lastCell = null;
    this.hoverCell = null;
    this.highlightRegion = null;
    this.loadToken = 0;

    /* 3D Orbit Camera state */
    this.cam = {yaw: 0.72, pitch: 0.62, dist: 21.0, targetYaw: 0.72, targetPitch: 0.62, targetDist: 21.0};
    this.animTime = 0;
    this.meshDirty = true;

    this.bindUI();
    this.initGL();
    this.startLoop();
  }

  bindUI() {
    document.querySelectorAll("[data-city-tile]").forEach(btn => {
      btn.onclick = () => {
        this.activeTile = btn.dataset.cityTile;
        document.querySelectorAll("[data-city-tile]").forEach(b => b.classList.toggle("active", b === btn));
        if (this.orbitMode) {
          this.orbitMode = false;
          document.querySelector("#city-orbit-mode").classList.remove("active");
          this.glCanvas.classList.remove("orbiting");
        }
      };
    });

    document.querySelector("#city-orbit-mode").onclick = () => {
      this.orbitMode = !this.orbitMode;
      document.querySelector("#city-orbit-mode").classList.toggle("active", this.orbitMode);
      this.glCanvas.classList.toggle("orbiting", this.orbitMode);
    };

    document.querySelector("#city-rotate-90").onclick = () => {
      this.cam.targetYaw += Math.PI / 2;
    };

    document.querySelector("#city-cam-reset").onclick = () => {
      this.cam.targetYaw = 0.72;
      this.cam.targetPitch = 0.62;
      this.cam.targetDist = 21.0;
    };

    document.querySelector("#city-sun-toggle").onclick = () => {
      this.dusk = !this.dusk;
      document.querySelector("#city-sun-toggle").classList.toggle("active", this.dusk);
      this.meshDirty = true;
    };

    document.querySelector("#city-grid-toggle").onclick = () => {
      this.showGrid = !this.showGrid;
      document.querySelector("#city-grid-toggle").classList.toggle("active", this.showGrid);
      this.meshDirty = true;
    };

    document.querySelector("#city-undo").onclick = () => this.history(-1);
    document.querySelector("#city-redo").onclick = () => this.history(1);
    document.querySelector("#city-preset-eco").onclick = () => this.applyPreset("eco");
    document.querySelector("#city-preset-ind").onclick = () => this.applyPreset("industrial");
    document.querySelector("#city-preset-harbor").onclick = () => this.applyPreset("harbor");
    document.querySelector("#city-preset-suburb").onclick = () => this.applyPreset("suburb");
    document.querySelector("#city-preset-farm").onclick = () => this.applyPreset("farm");

    this.glCanvas.addEventListener("contextmenu", e => e.preventDefault());
    this.glCanvas.addEventListener("pointerdown", e => this.onPointerDown(e));
    this.glCanvas.addEventListener("pointermove", e => this.onPointerMove(e));
    this.glCanvas.addEventListener("pointerup", () => this.onPointerUp());
    this.glCanvas.addEventListener("pointercancel", () => this.onPointerUp());
    this.glCanvas.addEventListener("pointerleave", () => {
      this.hoverCell = null;
      document.querySelector("#city-hover-coord").textContent = "3D · Left-click build · Right-drag orbit · Scroll zoom";
    });
    this.glCanvas.addEventListener("wheel", e => {
      e.preventDefault();
      this.cam.targetDist = Math.max(7.0, Math.min(38, this.cam.targetDist * (e.deltaY > 0 ? 1.12 : 0.89)));
    }, {passive: false});

    new ResizeObserver(() => this.resize()).observe(this.stage);
  }

  /* ---- WebGL Setup & Shaders ---- */
  initGL() {
    const gl = this.glCanvas.getContext("webgl", {antialias: true, alpha: true});
    this.gl = gl;
    if (!gl) return;

    const vsSrc = `
      attribute vec3 aPos;
      attribute vec3 aNorm;
      attribute vec3 aCol;
      attribute float aMat;
      uniform mat4 uMVP;
      varying vec3 vNorm;
      varying vec3 vCol;
      varying vec3 vPos;
      varying float vMat;
      void main() {
        gl_Position = uMVP * vec4(aPos, 1.0);
        vNorm = aNorm;
        vCol = aCol;
        vPos = aPos;
        vMat = aMat;
      }
    `;
    const fsSrc = `
      precision mediump float;
      varying vec3 vNorm;
      varying vec3 vCol;
      varying vec3 vPos;
      varying float vMat;
      uniform vec3 uSunDir;
      uniform vec3 uSunCol;
      uniform vec3 uSkyCol;
      uniform vec3 uGroundCol;
      uniform vec3 uCamPos;
      uniform float uTime;
      uniform float uDusk;
      void main() {
        vec3 N = normalize(vNorm);
        vec3 L = normalize(uSunDir);
        vec3 V = normalize(uCamPos - vPos);
        float diff = max(dot(N, L), 0.0);
        float back = max(dot(N, -L), 0.0) * 0.14;
        float hemi = N.y * 0.5 + 0.5;
        vec3 amb = mix(uGroundCol, uSkyCol, hemi) * 0.54;
        float ao = clamp(0.76 + vPos.y * 0.14, 0.72, 1.0);

        vec3 base = vCol;
        vec3 col = base * (amb + uSunCol * (diff * 0.82 + back)) * ao;

        /* vMat: 1.0 = water, 2.0 = glass/emissive window, 3.0 = lamp glow */
        if (vMat > 0.5 && vMat < 1.5) {
          float w1 = sin(vPos.x * 5.2 + uTime * 2.1) * cos(vPos.z * 4.8 - uTime * 1.6);
          float w2 = sin((vPos.x + vPos.z) * 8.0 - uTime * 2.8);
          vec3 Nw = normalize(vec3((w1 + w2 * 0.5) * 0.10, 1.0, (w1 - w2 * 0.5) * 0.10));
          float fresnel = pow(1.0 - max(dot(Nw, V), 0.0), 3.0);
          vec3 H = normalize(L + V);
          float spec = pow(max(dot(Nw, H), 0.0), 48.0);
          float rippleTint = (w1 * 0.5 + 0.5) * 0.08;
          col = mix(col + rippleTint, uSkyCol * 0.85, fresnel * 0.45) + uSunCol * spec * 0.75;
        } else if (vMat > 1.5 && vMat < 2.5) {
          vec3 H = normalize(L + V);
          float spec = pow(max(dot(N, H), 0.0), 32.0);
          col += uSunCol * spec * 0.42;
          if (uDusk > 0.5) {
            col = mix(col, base * 1.35 + vec3(0.28, 0.18, 0.04), 0.65);
          }
        } else if (vMat > 2.5) {
          col = base * (uDusk > 0.5 ? 1.55 : 1.05);
        }

        /* Subtle distance atmospheric haze */
        float dist = length(uCamPos - vPos);
        float fog = clamp((dist - 26.0) / 36.0, 0.0, 0.35);
        col = mix(col, uSkyCol, fog);

        gl_FragColor = vec4(col, 1.0);
      }
    `;
    const compile = (type, src) => {
      const sh = gl.createShader(type);
      gl.shaderSource(sh, src);
      gl.compileShader(sh);
      return sh;
    };
    const prog = gl.createProgram();
    gl.attachShader(prog, compile(gl.VERTEX_SHADER, vsSrc));
    gl.attachShader(prog, compile(gl.FRAGMENT_SHADER, fsSrc));
    gl.linkProgram(prog);
    this.prog = prog;

    this.loc = {
      aPos: gl.getAttribLocation(prog, "aPos"),
      aNorm: gl.getAttribLocation(prog, "aNorm"),
      aCol: gl.getAttribLocation(prog, "aCol"),
      aMat: gl.getAttribLocation(prog, "aMat"),
      uMVP: gl.getUniformLocation(prog, "uMVP"),
      uSunDir: gl.getUniformLocation(prog, "uSunDir"),
      uSunCol: gl.getUniformLocation(prog, "uSunCol"),
      uSkyCol: gl.getUniformLocation(prog, "uSkyCol"),
      uGroundCol: gl.getUniformLocation(prog, "uGroundCol"),
      uCamPos: gl.getUniformLocation(prog, "uCamPos"),
      uTime: gl.getUniformLocation(prog, "uTime"),
      uDusk: gl.getUniformLocation(prog, "uDusk")
    };

    this.vbo = gl.createBuffer();
    this.lineVbo = gl.createBuffer();
    this.vertexCount = 0;
    this.lineCount = 0;
    gl.enable(gl.DEPTH_TEST);
    gl.enable(gl.CULL_FACE);
    gl.cullFace(gl.BACK);
  }

  resize() {
    if (!this.glCanvas || !this.stage.clientWidth) return;
    const dpr = Math.min(2, window.devicePixelRatio || 1);
    const w = Math.max(100, Math.floor(this.stage.clientWidth * dpr));
    const h = Math.max(100, Math.floor(this.stage.clientHeight * dpr));
    if (this.glCanvas.width !== w || this.glCanvas.height !== h) {
      this.glCanvas.width = w;
      this.glCanvas.height = h;
    }
  }

  /* Matrix helpers */
  matMul(a, b) {
    const out = new Float32Array(16);
    for (let c = 0; c < 4; c++) {
      for (let r = 0; r < 4; r++) {
        out[c * 4 + r] = a[0 * 4 + r] * b[c * 4 + 0] + a[1 * 4 + r] * b[c * 4 + 1] +
                         a[2 * 4 + r] * b[c * 4 + 2] + a[3 * 4 + r] * b[c * 4 + 3];
      }
    }
    return out;
  }

  matPersp(fovy, aspect, near, far) {
    const f = 1 / Math.tan(fovy / 2), nf = 1 / (near - far);
    return new Float32Array([
      f / aspect, 0, 0, 0,
      0, f, 0, 0,
      0, 0, (far + near) * nf, -1,
      0, 0, 2 * far * near * nf, 0
    ]);
  }

  matLookAt(eye, center) {
    let fx = center[0] - eye[0], fy = center[1] - eye[1], fz = center[2] - eye[2];
    const fl = Math.hypot(fx, fy, fz) || 1;
    fx /= fl; fy /= fl; fz /= fl;
    let sx = -fz, sy = 0, sz = fx;
    const sl = Math.hypot(sx, sy, sz) || 1;
    sx /= sl; sz /= sl;
    const ux = sy * fz - sz * fy;
    const uy = sz * fx - sx * fz;
    const uz = sx * fy - sy * fx;
    return new Float32Array([
      sx, ux, -fx, 0,
      sy, uy, -fy, 0,
      sz, uz, -fz, 0,
      -(sx * eye[0] + sy * eye[1] + sz * eye[2]),
      -(ux * eye[0] + uy * eye[1] + uz * eye[2]),
      (fx * eye[0] + fy * eye[1] + fz * eye[2]),
      1
    ]);
  }

  cameraVectors() {
    const cx = 8, cy = 0.25, cz = 8;
    const cosP = Math.cos(this.cam.pitch);
    const ex = cx + this.cam.dist * cosP * Math.cos(this.cam.yaw);
    const ey = cy + this.cam.dist * Math.sin(this.cam.pitch);
    const ez = cz + this.cam.dist * cosP * Math.sin(this.cam.yaw);
    const eye = [ex, ey, ez];
    const aspect = (this.glCanvas.width || 1) / (this.glCanvas.height || 1);
    const proj = this.matPersp(0.66, aspect, 0.5, 130);
    const view = this.matLookAt(eye, [cx, cy, cz]);
    return {eye, proj, view, mvp: this.matMul(proj, view)};
  }

  cellFromEvent(event) {
    const box = this.glCanvas.getBoundingClientRect();
    if (!box.width || !box.height) return null;
    const nx = ((event.clientX - box.left) / box.width) * 2 - 1;
    const ny = -(((event.clientY - box.top) / box.height) * 2 - 1);
    const {eye} = this.cameraVectors();
    const cx = 8, cy = 0.25, cz = 8;
    let fx = cx - eye[0], fy = cy - eye[1], fz = cz - eye[2];
    const fl = Math.hypot(fx, fy, fz) || 1;
    fx /= fl; fy /= fl; fz /= fl;
    let sx = -fz, sz = fx;
    const sl = Math.hypot(sx, sz) || 1;
    sx /= sl; sz /= sl;
    const ux = -sz * fy, uy = sz * fx - sx * fz, uz = sx * fy;

    const tanHalf = Math.tan(0.66 / 2);
    const aspect = box.width / box.height;
    const dx = fx + sx * (nx * tanHalf * aspect) + ux * (ny * tanHalf);
    const dy = fy + uy * (ny * tanHalf);
    const dz = fz + sz * (nx * tanHalf * aspect) + uz * (ny * tanHalf);
    if (Math.abs(dy) < 1e-5) return null;
    const t = -eye[1] / dy;
    if (t <= 0) return null;
    const wx = eye[0] + dx * t;
    const wz = eye[2] + dz * t;
    const gx = Math.floor(wx), gy = Math.floor(wz);
    if (gx < 0 || gy < 0 || gx >= this.GRID || gy >= this.GRID) return null;
    return {gx, gy};
  }

  /* ---- 3D Mesh Primitives (10 floats/vertex: pos3, norm3, col3, mat1) ---- */
  pushTri(arr, p0, p1, p2, n, c, mat = 0) {
    arr.push(
      p0[0], p0[1], p0[2], n[0], n[1], n[2], c[0], c[1], c[2], mat,
      p1[0], p1[1], p1[2], n[0], n[1], n[2], c[0], c[1], c[2], mat,
      p2[0], p2[1], p2[2], n[0], n[1], n[2], c[0], c[1], c[2], mat
    );
  }

  pushQuad(arr, p0, p1, p2, p3, n, c, mat = 0) {
    this.pushTri(arr, p0, p1, p2, n, c, mat);
    this.pushTri(arr, p0, p2, p3, n, c, mat);
  }

  pushBox(arr, x0, y0, z0, x1, y1, z1, cTop, cSide, cBottom, mat = 0) {
    const cs = cSide || cTop, cb = cBottom || cs;
    this.pushQuad(arr, [x0,y1,z1], [x1,y1,z1], [x1,y1,z0], [x0,y1,z0], [0,1,0], cTop, mat);
    this.pushQuad(arr, [x0,y0,z0], [x1,y0,z0], [x1,y0,z1], [x0,y0,z1], [0,-1,0], cb, mat);
    this.pushQuad(arr, [x0,y0,z1], [x1,y0,z1], [x1,y1,z1], [x0,y1,z1], [0,0,1], cs, mat);
    this.pushQuad(arr, [x1,y0,z0], [x0,y0,z0], [x0,y1,z0], [x1,y1,z0], [0,0,-1], cs, mat);
    this.pushQuad(arr, [x1,y0,z1], [x1,y0,z0], [x1,y1,z0], [x1,y1,z1], [1,0,0], cs, mat);
    this.pushQuad(arr, [x0,y0,z0], [x0,y0,z1], [x0,y1,z1], [x0,y1,z0], [-1,0,0], cs, mat);
  }

  pushGableRoof(arr, x0, y0, z0, x1, yTop, z1, col, gableCol) {
    const xm = (x0 + x1) * 0.5;
    const dx = (x1 - x0) * 0.5, dy = yTop - y0;
    const len = Math.hypot(dx, dy) || 1;
    const nx = dy / len, ny = dx / len;
    this.pushQuad(arr, [x0,y0,z1], [xm,yTop,z1], [xm,yTop,z0], [x0,y0,z0], [-nx, ny, 0], col);
    this.pushQuad(arr, [xm,yTop,z1], [x1,y0,z1], [x1,y0,z0], [xm,yTop,z0], [nx, ny, 0], col);
    this.pushQuad(arr, [x0,y0,z0], [x1,y0,z0], [x1,y0,z1], [x0,y0,z1], [0,-1,0], [0.35,0.32,0.28]);
    const gc = gableCol || col;
    this.pushTri(arr, [x0,y0,z1], [x1,y0,z1], [xm,yTop,z1], [0,0,1], gc);
    this.pushTri(arr, [x1,y0,z0], [x0,y0,z0], [xm,yTop,z0], [0,0,-1], gc);
  }

  pushPrism(arr, cx, y0, cz, rBot, rTop, h, sides, col) {
    const yt = y0 + h;
    for (let i = 0; i < sides; i++) {
      const a0 = -(i / sides) * Math.PI * 2;
      const a1 = -((i + 1) / sides) * Math.PI * 2;
      const c0 = Math.cos(a0), s0 = Math.sin(a0);
      const c1 = Math.cos(a1), s1 = Math.sin(a1);
      const p0 = [cx + c0 * rBot, y0, cz + s0 * rBot];
      const p1 = [cx + c1 * rBot, y0, cz + s1 * rBot];
      const p2 = [cx + c1 * rTop, yt, cz + s1 * rTop];
      const p3 = [cx + c0 * rTop, yt, cz + s0 * rTop];
      const am = (a0 + a1) * 0.5;
      const n = [Math.cos(am), 0.45, Math.sin(am)];
      if (rTop > 0.001) {
        this.pushQuad(arr, p0, p1, p2, p3, n, col);
        this.pushTri(arr, [cx, yt, cz], p3, p2, [0, 1, 0], col);
      } else {
        this.pushTri(arr, p0, p1, [cx, yt, cz], n, col);
      }
      this.pushTri(arr, [cx, y0, cz], p1, p0, [0, -1, 0], col);
    }
  }

  pushCanopySphere(arr, cx, cy, cz, rx, ry, rz, col) {
    /* Smooth 10-sided 3-ring rounded canopy (CCW outward winding) */
    const segs = 10;
    const rings = [[-1, 0], [-0.55, 0.84], [0.25, 0.97], [0.80, 0.60], [1, 0]];
    for (let r = 0; r < rings.length - 1; r++) {
      const [y0n, rad0] = rings[r], [y1n, rad1] = rings[r + 1];
      for (let i = 0; i < segs; i++) {
        const a0 = -(i / segs) * Math.PI * 2;
        const a1 = -((i + 1) / segs) * Math.PI * 2;
        const p0 = [cx + Math.cos(a0) * rx * rad0, cy + y0n * ry, cz + Math.sin(a0) * rz * rad0];
        const p1 = [cx + Math.cos(a1) * rx * rad0, cy + y0n * ry, cz + Math.sin(a1) * rz * rad0];
        const p2 = [cx + Math.cos(a1) * rx * rad1, cy + y1n * ry, cz + Math.sin(a1) * rz * rad1];
        const p3 = [cx + Math.cos(a0) * rx * rad1, cy + y1n * ry, cz + Math.sin(a0) * rz * rad1];
        const am = (a0 + a1) * 0.5;
        const ym = (y0n + y1n) * 0.5;
        const n = [Math.cos(am), ym, Math.sin(am)];
        if (rad0 < 0.01) this.pushTri(arr, p0, p2, p3, n, col);
        else if (rad1 < 0.01) this.pushTri(arr, p0, p1, p2, n, col);
        else this.pushQuad(arr, p0, p1, p2, p3, n, col);
      }
    }
  }

  pushLineBox(lines, x0, y0, z0, x1, y1, z1, c) {
    const seg = (a, b) => {
      lines.push(a[0], a[1], a[2], 0, 1, 0, c[0], c[1], c[2], 0);
      lines.push(b[0], b[1], b[2], 0, 1, 0, c[0], c[1], c[2], 0);
    };
    seg([x0,y0,z0],[x1,y0,z0]); seg([x1,y0,z0],[x1,y0,z1]); seg([x1,y0,z1],[x0,y0,z1]); seg([x0,y0,z1],[x0,y0,z0]);
    seg([x0,y1,z0],[x1,y1,z0]); seg([x1,y1,z0],[x1,y1,z1]); seg([x1,y1,z1],[x0,y1,z1]); seg([x0,y1,z1],[x0,y1,z0]);
    seg([x0,y0,z0],[x0,y1,z0]); seg([x1,y0,z0],[x1,y1,z0]); seg([x1,y0,z1],[x1,y1,z1]); seg([x0,y0,z1],[x0,y1,z1]);
  }

  /* ---- Architectural Tile Generators ---- */
  buildVilla(v, gx, gy, odd, winMat) {
    const wall = odd ? [0.95, 0.92, 0.86] : [0.91, 0.89, 0.84];
    const wallShade = [0.85, 0.82, 0.76];
    const roof = odd ? [0.74, 0.35, 0.25] : [0.36, 0.42, 0.49];
    const trim = [0.32, 0.28, 0.25];
    const winCol = this.dusk ? [1.0, 0.83, 0.42] : [0.46, 0.70, 0.86];

    /* Concrete garden pad + walkway + front hedge */
    this.pushBox(v, gx + 0.08, 0, gy + 0.08, gx + 0.92, 0.05, gy + 0.92, [0.56, 0.72, 0.42], [0.58, 0.56, 0.51]);
    this.pushBox(v, gx + 0.42, 0.05, gy + 0.76, gx + 0.58, 0.065, gy + 0.94, [0.80, 0.78, 0.73], [0.70, 0.68, 0.64]);
    this.pushBox(v, gx + 0.12, 0.05, gy + 0.82, gx + 0.36, 0.16, gy + 0.89, [0.27, 0.52, 0.26], [0.22, 0.43, 0.22]);
    this.pushBox(v, gx + 0.64, 0.05, gy + 0.82, gx + 0.88, 0.16, gy + 0.89, [0.27, 0.52, 0.26], [0.22, 0.43, 0.22]);

    /* Main 2-story living wing */
    this.pushBox(v, gx + 0.18, 0.05, gy + 0.18, gx + 0.70, 0.74, gy + 0.74, wall, wallShade);
    /* Side garage/sunroom wing */
    this.pushBox(v, gx + 0.66, 0.05, gy + 0.30, gx + 0.88, 0.46, gy + 0.76, wall, wallShade);
    this.pushGableRoof(v, gx + 0.64, 0.46, gy + 0.26, gx + 0.91, 0.66, gy + 0.80, roof, wallShade);

    /* Main pitched gable roof with overhang */
    this.pushGableRoof(v, gx + 0.12, 0.74, gy + 0.13, gx + 0.76, 1.16, gy + 0.79, roof, wall);
    /* Stone chimney */
    this.pushBox(v, gx + 0.52, 0.85, gy + 0.24, gx + 0.62, 1.26, gy + 0.34, trim, [0.58, 0.38, 0.31]);

    /* Front porch canopy & columns */
    this.pushBox(v, gx + 0.34, 0.38, gy + 0.74, gx + 0.56, 0.42, gy + 0.84, roof, trim);
    this.pushBox(v, gx + 0.35, 0.05, gy + 0.80, gx + 0.38, 0.38, gy + 0.83, wall, wallShade);
    this.pushBox(v, gx + 0.52, 0.05, gy + 0.80, gx + 0.55, 0.38, gy + 0.83, wall, wallShade);
    /* Front door */
    this.pushBox(v, gx + 0.41, 0.05, gy + 0.73, gx + 0.50, 0.34, gy + 0.76, [0.42, 0.26, 0.18], [0.42, 0.26, 0.18]);

    /* Framed windows on all 4 facades */
    this.pushBox(v, gx + 0.23, 0.46, gy + 0.73, gx + 0.35, 0.62, gy + 0.76, winCol, winCol, winCol, winMat);
    this.pushBox(v, gx + 0.53, 0.46, gy + 0.73, gx + 0.65, 0.62, gy + 0.76, winCol, winCol, winCol, winMat);
    this.pushBox(v, gx + 0.25, 0.46, gy + 0.16, gx + 0.40, 0.62, gy + 0.19, winCol, winCol, winCol, winMat);
    this.pushBox(v, gx + 0.48, 0.46, gy + 0.16, gx + 0.63, 0.62, gy + 0.19, winCol, winCol, winCol, winMat);
    this.pushBox(v, gx + 0.16, 0.44, gy + 0.34, gx + 0.19, 0.60, gy + 0.56, winCol, winCol, winCol, winMat);
    /* Garage door */
    this.pushBox(v, gx + 0.70, 0.05, gy + 0.75, gx + 0.84, 0.34, gy + 0.78, [0.68, 0.68, 0.66], [0.68, 0.68, 0.66]);
  }

  buildTower(v, gx, gy, winMat) {
    const variant = (gx * 7 + gy * 13) % 3;
    const glassCol = this.dusk ? [1.0, 0.82, 0.42] : [0.44, 0.66, 0.82];
    const stone = [0.74, 0.74, 0.72];
    const plaza = [0.64, 0.66, 0.68];

    /* Architectural plaza podium */
    this.pushBox(v, gx + 0.04, 0, gy + 0.04, gx + 0.96, 0.10, gy + 0.96, plaza, [0.50, 0.52, 0.54]);

    if (variant === 0) {
      /* Sleek Glass Curtain-Wall Skyscraper */
      const h = 2.65;
      const fin = [0.24, 0.29, 0.35];
      this.pushBox(v, gx + 0.12, 0.10, gy + 0.12, gx + 0.88, 0.42, gy + 0.88, [0.42, 0.45, 0.48], stone);
      this.pushBox(v, gx + 0.18, 0.42, gy + 0.18, gx + 0.82, h, gy + 0.82, fin, glassCol, fin, winMat);
      /* Vertical aluminum mullions on all 4 sides */
      for (const offset of [0.22, 0.40, 0.60, 0.78]) {
        this.pushBox(v, gx + offset - 0.02, 0.42, gy + 0.16, gx + offset + 0.02, h + 0.04, gy + 0.84, fin, fin);
        this.pushBox(v, gx + 0.16, 0.42, gy + offset - 0.02, gx + 0.84, h + 0.04, gy + offset + 0.02, fin, fin);
      }
      /* Floor spandrels */
      for (let fy = 0.78; fy < h; fy += 0.42) {
        this.pushBox(v, gx + 0.16, fy, gy + 0.16, gx + 0.84, fy + 0.08, gy + 0.84, fin, fin);
      }
      /* Rooftop crown & beacon */
      this.pushBox(v, gx + 0.28, h, gy + 0.28, gx + 0.72, h + 0.22, gy + 0.72, [0.32, 0.37, 0.43], fin);
      this.pushBox(v, gx + 0.48, h + 0.22, gy + 0.48, gx + 0.52, h + 0.65, gy + 0.52, [0.92, 0.38, 0.28], [0.75, 0.78, 0.82], [0.75, 0.78, 0.82], 3.0);
    } else if (variant === 1) {
      /* Art-Deco 3-Tier Setback Tower */
      const facade = [0.46, 0.48, 0.52];
      const trim = [0.29, 0.32, 0.37];
      this.pushBox(v, gx + 0.12, 0.10, gy + 0.12, gx + 0.88, 1.55, gy + 0.88, trim, facade);
      this.pushBox(v, gx + 0.20, 1.55, gy + 0.20, gx + 0.80, 2.75, gy + 0.80, trim, facade);
      this.pushBox(v, gx + 0.30, 2.75, gy + 0.30, gx + 0.70, 3.45, gy + 0.70, [0.55, 0.58, 0.62], facade);
      /* Window bands */
      for (let wy = 0.32; wy < 1.45; wy += 0.32) {
        this.pushBox(v, gx + 0.11, wy, gy + 0.20, gx + 0.89, wy + 0.15, gy + 0.80, glassCol, glassCol, glassCol, winMat);
        this.pushBox(v, gx + 0.20, wy, gy + 0.11, gx + 0.80, wy + 0.15, gy + 0.89, glassCol, glassCol, glassCol, winMat);
      }
      for (let wy = 1.72; wy < 2.65; wy += 0.32) {
        this.pushBox(v, gx + 0.19, wy, gy + 0.26, gx + 0.81, wy + 0.15, gy + 0.74, glassCol, glassCol, glassCol, winMat);
        this.pushBox(v, gx + 0.26, wy, gy + 0.19, gx + 0.74, wy + 0.15, gy + 0.81, glassCol, glassCol, glassCol, winMat);
      }
      /* Twin spires */
      this.pushBox(v, gx + 0.40, 3.45, gy + 0.48, gx + 0.44, 4.15, gy + 0.52, [0.88, 0.75, 0.42], [0.76, 0.78, 0.82]);
      this.pushBox(v, gx + 0.56, 3.45, gy + 0.48, gx + 0.60, 4.15, gy + 0.52, [0.88, 0.75, 0.42], [0.76, 0.78, 0.82]);
    } else {
      /* Modern Eco-Terrace Mixed-Use Tower */
      const copper = [0.62, 0.43, 0.34];
      const dark = [0.25, 0.31, 0.36];
      this.pushBox(v, gx + 0.10, 0.10, gy + 0.10, gx + 0.90, 1.05, gy + 0.90, [0.34, 0.56, 0.32], [0.42, 0.46, 0.50]);
      /* Green rooftop terrace planters */
      this.pushBox(v, gx + 0.14, 1.05, gy + 0.14, gx + 0.86, 1.12, gy + 0.86, [0.33, 0.59, 0.32], [0.55, 0.48, 0.40]);
      /* Upper sleek tower shifted slightly for architectural interest */
      this.pushBox(v, gx + 0.22, 1.12, gy + 0.22, gx + 0.78, 2.50, gy + 0.78, dark, copper);
      for (let wy = 0.30; wy < 0.95; wy += 0.30) {
        this.pushBox(v, gx + 0.09, wy, gy + 0.18, gx + 0.91, wy + 0.14, gy + 0.82, glassCol, glassCol, glassCol, winMat);
        this.pushBox(v, gx + 0.18, wy, gy + 0.09, gx + 0.82, wy + 0.14, gy + 0.91, glassCol, glassCol, glassCol, winMat);
      }
      for (let wy = 1.28; wy < 2.40; wy += 0.32) {
        this.pushBox(v, gx + 0.21, wy, gy + 0.28, gx + 0.79, wy + 0.15, gy + 0.72, glassCol, glassCol, glassCol, winMat);
        this.pushBox(v, gx + 0.28, wy, gy + 0.21, gx + 0.72, wy + 0.15, gy + 0.79, glassCol, glassCol, glassCol, winMat);
      }
      this.pushBox(v, gx + 0.34, 2.50, gy + 0.34, gx + 0.66, 2.72, gy + 0.66, [0.45, 0.49, 0.53], dark);
    }
  }

  buildForest(v, gx, gy) {
    const spots = [
      {x: gx + 0.26, z: gy + 0.28, s: 0.90, pine: true},
      {x: gx + 0.72, z: gy + 0.28, s: 1.05, pine: false},
      {x: gx + 0.48, z: gy + 0.68, s: 1.12, pine: true},
      {x: gx + 0.76, z: gy + 0.74, s: 0.82, pine: false}
    ];
    for (const tr of spots) {
      /* Ground shadow disc */
      this.pushPrism(v, tr.x + 0.03, 0.005, tr.z + 0.03, 0.20 * tr.s, 0.20 * tr.s, 0.01, 8, [0.27, 0.42, 0.21]);
      /* Trunk */
      this.pushPrism(v, tr.x, 0, tr.z, 0.05 * tr.s, 0.035 * tr.s, 0.28 * tr.s, 6, [0.43, 0.29, 0.19]);
      if (tr.pine) {
        this.pushPrism(v, tr.x, 0.22 * tr.s, tr.z, 0.23 * tr.s, 0, 0.48 * tr.s, 7, [0.20, 0.45, 0.23]);
        this.pushPrism(v, tr.x, 0.46 * tr.s, tr.z, 0.18 * tr.s, 0, 0.42 * tr.s, 7, [0.26, 0.54, 0.28]);
        this.pushPrism(v, tr.x, 0.70 * tr.s, tr.z, 0.12 * tr.s, 0, 0.32 * tr.s, 7, [0.34, 0.63, 0.34]);
      } else {
        this.pushCanopySphere(v, tr.x, 0.46 * tr.s, tr.z, 0.22 * tr.s, 0.24 * tr.s, 0.22 * tr.s, [0.29, 0.56, 0.28]);
        this.pushCanopySphere(v, tr.x + 0.07 * tr.s, 0.54 * tr.s, tr.z - 0.05 * tr.s, 0.14 * tr.s, 0.15 * tr.s, 0.14 * tr.s, [0.38, 0.66, 0.34]);
      }
    }
  }

  buildFarm(v, gx, gy, odd) {
    const soil = [0.43, 0.29, 0.18];
    const ridge = [0.35, 0.23, 0.14];
    const crop = odd ? [0.89, 0.71, 0.26] : [0.38, 0.67, 0.28];
    const barnRed = [0.73, 0.23, 0.20];
    const barnDark = [0.58, 0.18, 0.16];
    const cream = [0.95, 0.92, 0.86];
    const wood = [0.56, 0.39, 0.24];

    /* Tilled earth plot with raised crop rows */
    this.pushBox(v, gx + 0.06, 0, gy + 0.12, gx + 0.56, 0.04, gy + 0.92, soil, ridge);
    for (let r = 0; r < 4; r++) {
      const rx0 = gx + 0.10 + r * 0.115;
      this.pushBox(v, rx0, 0.04, gy + 0.16, rx0 + 0.075, 0.08, gy + 0.88, ridge, ridge);
      this.pushBox(v, rx0 + 0.01, 0.08, gy + 0.18, rx0 + 0.065, 0.18, gy + 0.86, crop, crop);
    }

    /* Wooden farm fence along left & front edge */
    for (let f = 0; f < 4; f++) {
      const fz = gy + 0.16 + f * 0.23;
      this.pushBox(v, gx + 0.03, 0, fz, gx + 0.06, 0.14, fz + 0.03, wood, wood);
    }
    this.pushBox(v, gx + 0.035, 0.09, gy + 0.16, gx + 0.055, 0.12, gy + 0.88, wood, wood);

    /* Classic Township Red Barn */
    this.pushBox(v, gx + 0.58, 0, gy + 0.10, gx + 0.94, 0.42, gy + 0.52, barnRed, barnDark);
    this.pushGableRoof(v, gx + 0.55, 0.42, gy + 0.07, gx + 0.97, 0.70, gy + 0.55, [0.46, 0.22, 0.18], barnRed);
    /* White barn doors & hayloft */
    this.pushBox(v, gx + 0.68, 0.02, gy + 0.51, gx + 0.84, 0.28, gy + 0.54, cream, cream);
    this.pushBox(v, gx + 0.72, 0.34, gy + 0.51, gx + 0.80, 0.44, gy + 0.54, cream, [0.35, 0.25, 0.18]);

    /* Cylindrical Silver Grain Silo + Dome Cap */
    this.pushPrism(v, gx + 0.80, 0, gy + 0.73, 0.12, 0.12, 0.64, 10, [0.80, 0.82, 0.83]);
    this.pushPrism(v, gx + 0.80, 0.64, gy + 0.73, 0.13, 0.0, 0.16, 10, [0.68, 0.31, 0.26]);

    /* Golden Hay Bales */
    this.pushBox(v, gx + 0.59, 0, gy + 0.66, gx + 0.68, 0.10, gy + 0.76, [0.90, 0.74, 0.30], [0.79, 0.63, 0.24]);
    this.pushBox(v, gx + 0.60, 0, gy + 0.79, gx + 0.69, 0.10, gy + 0.89, [0.90, 0.74, 0.30], [0.79, 0.63, 0.24]);
  }

  rebuildMesh() {
    if (!this.gl) return;
    const v = [];
    const lines = [];
    const winMat = 2.0;

    /* Earth plinth sits BELOW water level (-0.22) so recessed water at -0.07 is ALWAYS visible! */
    this.pushBox(v, -0.22, -0.90, -0.22, 16.22, -0.22, 16.22, [0.34, 0.30, 0.26], [0.40, 0.34, 0.28], [0.24, 0.20, 0.17]);
    /* Rim border frame around the 16x16 world */
    this.pushBox(v, -0.22, -0.22, -0.22, 16.22, -0.01, 0.0, [0.41, 0.57, 0.30], [0.34, 0.48, 0.25]);
    this.pushBox(v, -0.22, -0.22, 16.0, 16.22, -0.01, 16.22, [0.41, 0.57, 0.30], [0.34, 0.48, 0.25]);
    this.pushBox(v, -0.22, -0.22, 0.0, 0.0, -0.01, 16.0, [0.41, 0.57, 0.30], [0.34, 0.48, 0.25]);
    this.pushBox(v, 16.0, -0.22, 0.0, 16.22, -0.01, 16.0, [0.41, 0.57, 0.30], [0.34, 0.48, 0.25]);

    for (let gy = 0; gy < this.GRID; gy++) {
      for (let gx = 0; gx < this.GRID; gx++) {
        const t = this.grid[gy][gx];
        const odd = (gx + gy) & 1;
        const grassCol = odd ? [0.43, 0.63, 0.32] : [0.47, 0.67, 0.35];

        if (t === "lake") {
          /* Sandy lake bed at -0.21 */
          this.pushQuad(v, [gx, -0.21, gy + 1], [gx + 1, -0.21, gy + 1], [gx + 1, -0.21, gy], [gx, -0.21, gy],
                        [0, 1, 0], [0.46, 0.44, 0.34]);
          /* Shimmering 3D water surface at -0.07 (above plinth, below grass banks at 0.0!) */
          this.pushQuad(v, [gx, -0.07, gy + 1], [gx + 1, -0.07, gy + 1], [gx + 1, -0.07, gy], [gx, -0.07, gy],
                        [0, 1, 0], [0.16, 0.56, 0.80], 1.0);
          /* Embankment walls around water */
          const bank = [0.62, 0.56, 0.43];
          if (gy > 0 && this.grid[gy - 1][gx] !== "lake")
            this.pushQuad(v, [gx, -0.07, gy], [gx + 1, -0.07, gy], [gx + 1, 0, gy], [gx, 0, gy], [0,0,1], bank);
          if (gy < 15 && this.grid[gy + 1][gx] !== "lake")
            this.pushQuad(v, [gx + 1, -0.07, gy + 1], [gx, -0.07, gy + 1], [gx, 0, gy + 1], [gx + 1, 0, gy + 1], [0,0,-1], bank);
          if (gx > 0 && this.grid[gy][gx - 1] !== "lake")
            this.pushQuad(v, [gx, -0.07, gy + 1], [gx, -0.07, gy], [gx, 0, gy], [gx, 0, gy + 1], [1,0,0], bank);
          if (gx < 15 && this.grid[gy][gx + 1] !== "lake")
            this.pushQuad(v, [gx + 1, -0.07, gy], [gx + 1, -0.07, gy + 1], [gx + 1, 0, gy + 1], [gx + 1, 0, gy], [-1,0,0], bank);
          continue;
        }

        /* Ground tile at y = 0 with subtle side thickness down to -0.22 */
        this.pushQuad(v, [gx, 0, gy + 1], [gx + 1, 0, gy + 1], [gx + 1, 0, gy], [gx, 0, gy], [0, 1, 0], grassCol);

        if (t === "road") {
          const n = gy > 0 && this.grid[gy - 1][gx] === "road";
          const s = gy < 15 && this.grid[gy + 1][gx] === "road";
          const w = gx > 0 && this.grid[gy][gx - 1] === "road";
          const e = gx < 15 && this.grid[gy][gx + 1] === "road";
          const asphalt = [0.22, 0.25, 0.28];
          const sidewalk = [0.76, 0.77, 0.76];
          const stripe = [0.94, 0.80, 0.34];

          this.pushBox(v, gx + 0.02, 0, gy + 0.02, gx + 0.98, 0.04, gy + 0.98, sidewalk, [0.60, 0.61, 0.60]);
          this.pushBox(v, gx + 0.14, 0, gy + 0.14, gx + 0.86, 0.055, gy + 0.86, asphalt, asphalt);
          if (n) this.pushBox(v, gx + 0.14, 0, gy, gx + 0.86, 0.055, gy + 0.16, asphalt, asphalt);
          if (s) this.pushBox(v, gx + 0.14, 0, gy + 0.84, gx + 0.86, 0.055, gy + 1.0, asphalt, asphalt);
          if (w) this.pushBox(v, gx, 0, gy + 0.14, gx + 0.16, 0.055, gy + 0.86, asphalt, asphalt);
          if (e) this.pushBox(v, gx + 0.84, 0, gy + 0.14, gx + 1.0, 0.055, gy + 0.86, asphalt, asphalt);

          if ((w || e) && !n && !s) {
            this.pushBox(v, gx + 0.15, 0.055, gy + 0.48, gx + 0.40, 0.062, gy + 0.52, stripe, stripe);
            this.pushBox(v, gx + 0.60, 0.055, gy + 0.48, gx + 0.85, 0.062, gy + 0.52, stripe, stripe);
          } else if ((n || s) && !w && !e) {
            this.pushBox(v, gx + 0.48, 0.055, gy + 0.15, gx + 0.52, 0.062, gy + 0.40, stripe, stripe);
            this.pushBox(v, gx + 0.48, 0.055, gy + 0.60, gx + 0.52, 0.062, gy + 0.85, stripe, stripe);
          }
          /* Streetlamp on corner sidewalk */
          if ((gx + gy) % 2 === 0) {
            this.pushBox(v, gx + 0.07, 0.04, gy + 0.07, gx + 0.10, 0.42, gy + 0.10, [0.25, 0.28, 0.30], [0.25, 0.28, 0.30]);
            this.pushBox(v, gx + 0.05, 0.42, gy + 0.05, gx + 0.12, 0.47, gy + 0.12, [1.0, 0.90, 0.55], [1.0, 0.90, 0.55], [1.0, 0.90, 0.55], 3.0);
          }
        } else if (t === "house") {
          this.buildVilla(v, gx, gy, odd, winMat);
        } else if (t === "building") {
          this.buildTower(v, gx, gy, winMat);
        } else if (t === "tree") {
          this.buildForest(v, gx, gy);
        } else if (t === "farm") {
          this.buildFarm(v, gx, gy, odd);
        }
      }
    }

    if (this.showGrid) {
      const gc = [0.22, 0.28, 0.20];
      for (let i = 0; i <= this.GRID; i++) {
        lines.push(i, 0.012, 0, 0, 1, 0, gc[0], gc[1], gc[2], 0, i, 0.012, 16, 0, 1, 0, gc[0], gc[1], gc[2], 0);
        lines.push(0, 0.012, i, 0, 1, 0, gc[0], gc[1], gc[2], 0, 16, 0.012, i, 0, 1, 0, gc[0], gc[1], gc[2], 0);
      }
    }

    this.vertexCount = v.length / 10;
    this.lineCount = lines.length / 10;

    const gl = this.gl;
    gl.bindBuffer(gl.ARRAY_BUFFER, this.vbo);
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array(v), gl.STATIC_DRAW);
    gl.bindBuffer(gl.ARRAY_BUFFER, this.lineVbo);
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array(lines), gl.STATIC_DRAW);
    this.meshDirty = false;
  }

  startLoop() {
    const tick = now => {
      this.animTime = now * 0.001;
      this.cam.yaw += (this.cam.targetYaw - this.cam.yaw) * 0.22;
      this.cam.pitch += (this.cam.targetPitch - this.cam.pitch) * 0.22;
      this.cam.dist += (this.cam.targetDist - this.cam.dist) * 0.22;
      if (this.gl && !document.querySelector("#city-workspace").hidden) {
        this.render3D();
      }
      requestAnimationFrame(tick);
    };
    requestAnimationFrame(tick);
  }

  render3D() {
    const gl = this.gl;
    if (this.meshDirty) this.rebuildMesh();
    this.resize();
    gl.viewport(0, 0, this.glCanvas.width, this.glCanvas.height);

    if (this.dusk) {
      gl.clearColor(0.76, 0.62, 0.56, 0.0);
    } else {
      gl.clearColor(0.82, 0.89, 0.94, 0.0);
    }
    gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT);

    gl.useProgram(this.prog);
    const {eye, mvp} = this.cameraVectors();
    gl.uniformMatrix4fv(this.loc.uMVP, false, mvp);
    gl.uniform3f(this.loc.uCamPos, eye[0], eye[1], eye[2]);
    gl.uniform1f(this.loc.uTime, this.animTime);
    gl.uniform1f(this.loc.uDusk, this.dusk ? 1.0 : 0.0);

    if (this.dusk) {
      gl.uniform3f(this.loc.uSunDir, -0.75, 0.35, -0.55);
      gl.uniform3f(this.loc.uSunCol, 1.05, 0.76, 0.52);
      gl.uniform3f(this.loc.uSkyCol, 0.72, 0.58, 0.68);
      gl.uniform3f(this.loc.uGroundCol, 0.35, 0.28, 0.24);
    } else {
      gl.uniform3f(this.loc.uSunDir, 0.55, 0.82, 0.45);
      gl.uniform3f(this.loc.uSunCol, 1.0, 0.97, 0.90);
      gl.uniform3f(this.loc.uSkyCol, 0.78, 0.88, 0.98);
      gl.uniform3f(this.loc.uGroundCol, 0.42, 0.44, 0.36);
    }

    const stride = 10 * 4;
    const bindAttrib = buf => {
      gl.bindBuffer(gl.ARRAY_BUFFER, buf);
      gl.enableVertexAttribArray(this.loc.aPos);
      gl.vertexAttribPointer(this.loc.aPos, 3, gl.FLOAT, false, stride, 0);
      gl.enableVertexAttribArray(this.loc.aNorm);
      gl.vertexAttribPointer(this.loc.aNorm, 3, gl.FLOAT, false, stride, 12);
      gl.enableVertexAttribArray(this.loc.aCol);
      gl.vertexAttribPointer(this.loc.aCol, 3, gl.FLOAT, false, stride, 24);
      gl.enableVertexAttribArray(this.loc.aMat);
      gl.vertexAttribPointer(this.loc.aMat, 1, gl.FLOAT, false, stride, 36);
    };

    if (this.vertexCount > 0) {
      bindAttrib(this.vbo);
      gl.drawArrays(gl.TRIANGLES, 0, this.vertexCount);
    }

    const dynLines = [];
    if (this.hoverCell && !this.orbiting) {
      const {gx, gy} = this.hoverCell;
      this.pushLineBox(dynLines, gx + 0.02, 0.02, gy + 0.02, gx + 0.98, 0.55, gy + 0.98, [1.0, 0.98, 0.88]);
    }
    if (this.highlightRegion) {
      const r = this.highlightRegion;
      const x0 = r.x / this.TILE, z0 = r.y / this.TILE;
      const x1 = (r.x + r.width) / this.TILE, z1 = (r.y + r.height) / this.TILE;
      this.pushLineBox(dynLines, x0, 0.03, z0, x1, 2.5, z1, [0.76, 0.38, 0.24]);
    }

    if (this.lineCount > 0) {
      bindAttrib(this.lineVbo);
      gl.drawArrays(gl.LINES, 0, this.lineCount);
    }
    if (dynLines.length > 0) {
      if (!this.dynVbo) this.dynVbo = gl.createBuffer();
      bindAttrib(this.dynVbo);
      gl.bufferData(gl.ARRAY_BUFFER, new Float32Array(dynLines), gl.DYNAMIC_DRAW);
      gl.drawArrays(gl.LINES, 0, dynLines.length / 10);
    }
  }

  /* ---- Data & Quadtree Sync ---- */
  async load(url, draft) {
    const token = ++this.loadToken;
    const img = new Image();
    img.src = url;
    await img.decode();
    if (token !== this.loadToken) return;
    this.canvas.width = this.SIZE;
    this.canvas.height = this.SIZE;
    this.ctx.clearRect(0, 0, this.SIZE, this.SIZE);
    this.ctx.drawImage(img, 0, 0, this.SIZE, this.SIZE);
    this.baseline = this.snapshot();
    this.undo = [];
    this.redo = [];
    if (draft) {
      this.ctx.putImageData(draft.pixels, 0, 0);
      this.undo = draft.undo;
      this.redo = draft.redo;
    }
    this.syncGridFromCanvas();
    this.resize();
    this.buttons();
    this.updateStats();
    this.meshDirty = true;
  }

  draft() { return {pixels: this.snapshot(), undo: this.undo.slice(), redo: this.redo.slice()}; }
  snapshot() { return this.ctx.getImageData(0, 0, this.SIZE, this.SIZE); }
  png() { return this.canvas.toDataURL("image/png"); }

  remember() {
    this.undo.push(this.snapshot());
    if (this.undo.length > 25) this.undo.shift();
    this.redo = [];
    this.buttons();
  }

  buttons() {
    document.querySelector("#city-undo").disabled = !this.undo.length;
    document.querySelector("#city-redo").disabled = !this.redo.length;
  }

  history(dir) {
    if (this.painting) this.onPointerUp();
    const src = dir < 0 ? this.undo : this.redo;
    const dst = dir < 0 ? this.redo : this.undo;
    if (!src.length) return;
    dst.push(this.snapshot());
    this.ctx.putImageData(src.pop(), 0, 0);
    this.syncGridFromCanvas();
    this.meshDirty = true;
    this.buttons();
    this.changed();
  }

  changed() {
    const cur = this.snapshot().data;
    const base = this.baseline?.data;
    let dirty = !base || base.length !== cur.length;
    if (!dirty) {
      for (let i = 0; i < cur.length; i++) {
        if (cur[i] !== base[i]) { dirty = true; break; }
      }
    }
    this.updateStats();
    this.onChange(dirty);
  }

  drawTileOnCtx(c, gx, gy, kind) {
    const ox = gx * this.TILE, oy = gy * this.TILE;
    c.fillStyle = "#78a85a";
    c.fillRect(ox, oy, 32, 32);
    c.fillStyle = "#6b9b4e";
    c.fillRect(ox + 5, oy + 7, 2, 2);
    c.fillStyle = "#85b566";
    c.fillRect(ox + 22, oy + 20, 2, 2);
    if (kind === "grass") return;

    if (kind === "road") {
      c.fillStyle = "#4b525a";
      c.fillRect(ox, oy, 32, 32);
      c.fillStyle = "#c8cdd2";
      c.fillRect(ox, oy, 32, 2);
      c.fillRect(ox, oy + 30, 32, 2);
      c.fillStyle = "#e8c55a";
      c.fillRect(ox + 4, oy + 15, 8, 2);
      c.fillRect(ox + 20, oy + 15, 8, 2);
    } else if (kind === "house") {
      c.fillStyle = "#f3ead8";
      c.fillRect(ox + 6, oy + 13, 20, 14);
      c.fillStyle = "#c46545";
      for (let row = 0; row < 10; row++) {
        c.fillRect(ox + 4 + Math.floor((9 - row) / 2), oy + 4 + row, 24 - (9 - row), 1);
      }
      c.fillStyle = "#6d4c3d";
      c.fillRect(ox + 14, oy + 19, 4, 8);
      c.fillStyle = "#89c2d9";
      c.fillRect(ox + 8, oy + 16, 4, 4);
      c.fillRect(ox + 20, oy + 16, 4, 4);
    } else if (kind === "building") {
      c.fillStyle = "#9aa1a8";
      c.fillRect(ox + 2, oy + 2, 28, 28);
      c.fillStyle = "#526477";
      c.fillRect(ox + 5, oy + 4, 22, 25);
      c.fillStyle = "#394654";
      c.fillRect(ox + 5, oy + 3, 22, 2);
      c.fillStyle = "#f5d061";
      for (let wy = 7; wy <= 22; wy += 5) {
        for (let wx = 8; wx <= 21; wx += 5) {
          c.fillRect(ox + wx, oy + wy, 3, 3);
        }
      }
    } else if (kind === "tree") {
      c.fillStyle = "#6e4b32";
      c.fillRect(ox + 14, oy + 20, 4, 8);
      c.fillStyle = "#3b7a3e";
      c.fillRect(ox + 7, oy + 11, 18, 11);
      c.fillStyle = "#4e964f";
      c.fillRect(ox + 9, oy + 6, 14, 9);
      c.fillStyle = "#67b064";
      c.fillRect(ox + 12, oy + 4, 8, 5);
    } else if (kind === "lake") {
      c.fillStyle = "#3b8ec2";
      c.fillRect(ox, oy, 32, 32);
      c.fillStyle = "#7cc3eb";
      c.fillRect(ox + 5, oy + 8, 10, 2);
      c.fillRect(ox + 16, oy + 19, 10, 2);
      c.fillRect(ox + 7, oy + 25, 8, 2);
    } else if (kind === "farm") {
      /* Golden wheat field border so pixel (2,2) cleanly identifies farm tiles */
      c.fillStyle = "#c49642";
      c.fillRect(ox, oy, 32, 32);
      c.fillStyle = "#704c2e";
      c.fillRect(ox + 3, oy + 4, 15, 24);
      c.fillStyle = "#e6ba47";
      for (let r = 0; r < 3; r++) c.fillRect(ox + 5 + r * 4, oy + 6, 2, 20);
      c.fillStyle = "#b83b32";
      c.fillRect(ox + 19, oy + 5, 10, 11);
      c.fillStyle = "#f4efe6";
      c.fillRect(ox + 22, oy + 11, 4, 5);
      c.fillStyle = "#cfd4d6";
      c.fillRect(ox + 22, oy + 19, 6, 8);
    }
  }

  drawTileToQuadCanvas(gx, gy, kind) {
    if (gx < 0 || gy < 0 || gx >= this.GRID || gy >= this.GRID) return;
    this.grid[gy][gx] = kind;
    this.meshDirty = true;
    this.drawTileOnCtx(this.ctx, gx, gy, kind);
  }

  generateTemplatePng(templateKey) {
    const tmp = document.createElement("canvas");
    tmp.width = this.SIZE;
    tmp.height = this.SIZE;
    const tc = tmp.getContext("2d");
    const g = Array.from({length: this.GRID}, () => Array(this.GRID).fill("grass"));
    const set = (x, y, k) => { if (x >= 0 && y >= 0 && x < 16 && y < 16) g[y][x] = k; };

    if (templateKey === "metropolis") {
      for (let i = 0; i < 16; i++) { set(i, 5, "road"); set(i, 10, "road"); set(5, i, "road"); set(10, i, "road"); }
      [[2,2],[3,2],[4,2],[2,3],[4,3],[3,4],[6,6],[7,6],[8,6],[9,6],[6,9],[9,9],[11,2],[12,2],[13,3],[11,7],[12,7],[12,8],[3,11],[4,12],[7,12],[8,12],[12,12]].forEach(([x, y]) => set(x, y, "building"));
      [[7,7],[8,7],[7,8],[8,8]].forEach(([x, y]) => set(x, y, "tree"));
      set(13, 13, "lake"); set(14, 13, "lake"); set(13, 14, "lake"); set(14, 14, "lake");
      [[1,7],[2,7],[1,8],[2,8]].forEach(([x, y]) => set(x, y, "house"));
    } else if (templateKey === "coastal") {
      for (let y = 0; y < 16; y++) for (let x = 11; x < 16; x++) set(x, y, "lake");
      for (let x = 3; x <= 10; x++) { set(x, 7, "lake"); set(x, 8, "lake"); }
      for (let y = 3; y <= 12; y++) { set(9, y, "road"); }
      for (let x = 2; x <= 9; x++) { set(x, 4, "road"); set(x, 11, "road"); }
      [[4,3],[5,3],[6,3],[7,3],[10,4],[10,5],[10,10],[10,11],[4,12],[5,12],[7,12],[10,2]].forEach(([x, y]) => set(x, y, "house"));
      [[2,6],[2,7],[2,8],[3,5],[4,5],[6,10],[7,10],[2,13],[3,13]].forEach(([x, y]) => set(x, y, "tree"));
      [[8,3],[8,12]].forEach(([x, y]) => set(x, y, "building"));
    } else if (templateKey === "eco") {
      for (let i = 1; i < 15; i++) { set(i, 1, "tree"); set(i, 14, "tree"); set(1, i, "tree"); set(14, i, "tree"); }
      for (let y = 3; y <= 5; y++) for (let x = 3; x <= 5; x++) set(x, y, "tree");
      for (let y = 10; y <= 12; y++) for (let x = 10; x <= 12; x++) set(x, y, "tree");
      [[7,6],[8,6],[9,6],[7,7],[8,7],[9,7],[8,8],[9,8],[10,7],[10,8]].forEach(([x, y]) => set(x, y, "lake"));
      for (let x = 4; x <= 11; x++) set(x, 9, "road");
      [[4,8],[5,8],[6,8],[11,8],[5,10],[6,10],[7,10],[8,10]].forEach(([x, y]) => set(x, y, "house"));
    } else if (templateKey === "suburb") {
      for (let x = 2; x <= 13; x++) { set(x, 4, "road"); set(x, 11, "road"); }
      for (let y = 4; y <= 11; y++) { set(4, y, "road"); set(11, y, "road"); }
      [[3,3],[5,3],[6,3],[8,3],[9,3],[12,3],[3,5],[5,5],[6,5],[9,5],[10,5],[12,5],
       [3,10],[5,10],[6,10],[9,10],[10,10],[12,10],[3,12],[5,12],[7,12],[9,12],[12,12]].forEach(([x, y]) => set(x, y, "house"));
      [[7,6],[8,6],[7,7],[8,7]].forEach(([x, y]) => set(x, y, "lake"));
      [[6,7],[9,7],[7,8],[8,8],[2,7],[2,8],[13,7],[13,8]].forEach(([x, y]) => set(x, y, "tree"));
    } else if (templateKey === "farmstead") {
      for (let x = 1; x <= 14; x++) set(x, 8, "road");
      for (let y = 3; y <= 13; y++) set(8, y, "road");
      for (let y = 2; y <= 6; y++) for (let x = 2; x <= 6; x++) set(x, y, "farm");
      for (let y = 10; y <= 13; y++) for (let x = 2; x <= 6; x++) set(x, y, "farm");
      [[9,6],[10,6],[11,6],[9,7],[10,7],[10,9],[11,9],[12,9]].forEach(([x, y]) => set(x, y, "house"));
      [[12,3],[13,3],[12,4],[13,4],[13,11],[14,11],[13,12],[14,12]].forEach(([x, y]) => set(x, y, "lake"));
      [[1,2],[1,3],[7,2],[7,3],[11,3],[14,3],[11,12],[12,12]].forEach(([x, y]) => set(x, y, "tree"));
    }

    for (let y = 0; y < 16; y++) for (let x = 0; x < 16; x++) this.drawTileOnCtx(tc, x, y, g[y][x]);
    return tmp.toDataURL("image/png");
  }

  classifyTile(data, gx, gy) {
    const sample = (dx, dy) => {
      const idx = ((gy * this.TILE + dy) * this.SIZE + (gx * this.TILE + dx)) * 4;
      return [data[idx], data[idx + 1], data[idx + 2]];
    };
    const [r0, g0, b0] = sample(2, 2);
    if (r0 > 165 && r0 > g0 + 20 && r0 > b0 + 70) return "farm";
    if (b0 > r0 + 40 && b0 > g0 + 15) return "lake";
    if (Math.abs(r0 - g0) < 16 && r0 < 105) return "road";
    const [rRoof, gRoof, bRoof] = sample(16, 9);
    if (rRoof > 160 && rRoof > gRoof + 35) return "house";
    if (bRoof > rRoof + 8 && rRoof < 115 && gRoof < 120) return "building";
    const [rTree, gTree, bTree] = sample(16, 13);
    if (gTree > 105 && rTree < 95 && bTree < 95) return "tree";
    return "grass";
  }

  syncGridFromCanvas() {
    const data = this.snapshot().data;
    for (let gy = 0; gy < this.GRID; gy++) {
      for (let gx = 0; gx < this.GRID; gx++) {
        this.grid[gy][gx] = this.classifyTile(data, gx, gy);
      }
    }
  }

  updateStats() {
    const counts = {house: 0, building: 0, road: 0, tree: 0, farm: 0, lake: 0, grass: 0};
    for (let gy = 0; gy < this.GRID; gy++) {
      for (let gx = 0; gx < this.GRID; gx++) counts[this.grid[gy][gx]]++;
    }
    document.querySelector("#stat-house").textContent = counts.house;
    document.querySelector("#stat-building").textContent = counts.building;
    document.querySelector("#stat-road").textContent = counts.road;
    document.querySelector("#stat-tree").textContent = counts.tree;
    document.querySelector("#stat-farm").textContent = counts.farm;
    document.querySelector("#stat-lake").textContent = counts.lake;

    const ecoScore = counts.tree + counts.lake * 1.4;
    const indScore = counts.building * 2 + counts.road * 0.5;
    const pill = document.querySelector("#city-profile-pill");
    pill.classList.remove("eco", "industrial", "coastal", "suburb", "farm");
    if (ecoScore === 0 && indScore === 0 && counts.house === 0 && counts.farm === 0) {
      pill.textContent = "Empty Land";
    } else if (counts.farm >= 10 && counts.farm >= counts.building) {
      pill.textContent = "Agricultural Township";
      pill.classList.add("farm");
    } else if (counts.lake >= 34 && counts.lake >= counts.tree) {
      pill.textContent = "Coastal Harbor";
      pill.classList.add("coastal");
    } else if (counts.building >= 12 && counts.building >= counts.house) {
      pill.textContent = "Skyscraper Metropolis";
      pill.classList.add("industrial");
    } else if (counts.house >= 12 && counts.house > counts.building * 1.5 && counts.tree < 20) {
      pill.textContent = "Suburban Village";
      pill.classList.add("suburb");
    } else if (ecoScore > indScore * 1.25) {
      pill.textContent = "Eco-Friendly City";
      pill.classList.add("eco");
    } else if (indScore > ecoScore * 1.25) {
      pill.textContent = "Industrial City";
      pill.classList.add("industrial");
    } else {
      pill.textContent = "Balanced Town";
    }
  }

  /* ---- Pointer Events (3D Orbit + Tile Placement) ---- */
  onPointerDown(event) {
    if (event.button === 2 || event.button === 1 || (event.button === 0 && (this.orbitMode || event.altKey))) {
      this.glCanvas.setPointerCapture(event.pointerId);
      this.orbiting = {x: event.clientX, y: event.clientY, yaw: this.cam.targetYaw, pitch: this.cam.targetPitch};
      return;
    }
    if (event.button !== 0) return;
    const cell = this.cellFromEvent(event);
    if (!cell) return;
    this.glCanvas.setPointerCapture(event.pointerId);
    this.painting = true;
    this.paintTile = event.ctrlKey ? "grass" : this.activeTile;
    this.remember();
    this.drawTileToQuadCanvas(cell.gx, cell.gy, this.paintTile);
    this.lastCell = cell;
    this.hoverCell = cell;
  }

  onPointerMove(event) {
    if (this.orbiting) {
      this.cam.targetYaw = this.orbiting.yaw + (event.clientX - this.orbiting.x) * 0.008;
      this.cam.targetPitch = Math.max(0.22, Math.min(1.42, this.orbiting.pitch + (event.clientY - this.orbiting.y) * 0.007));
      return;
    }
    const cell = this.cellFromEvent(event);
    this.hoverCell = cell;
    document.querySelector("#city-hover-coord").textContent = cell ?
      "3D Tile (" + cell.gx + ", " + cell.gy + ") · 32×32 leaf" :
      "3D · Left-click build · Right-drag orbit · Scroll zoom";
    if (this.painting && cell && (!this.lastCell || this.lastCell.gx !== cell.gx || this.lastCell.gy !== cell.gy)) {
      this.drawTileToQuadCanvas(cell.gx, cell.gy, this.paintTile);
      this.lastCell = cell;
    }
  }

  onPointerUp() {
    if (this.orbiting) { this.orbiting = false; return; }
    if (!this.painting) return;
    this.painting = false;
    this.lastCell = null;
    this.changed();
  }

  applyPreset(mode) {
    this.remember();
    if (mode === "eco") {
      [[2,2],[3,2],[2,3],[4,2],[11,2],[12,2],[12,3],[3,12],[4,12],[4,13]].forEach(([x, y]) =>
        this.drawTileToQuadCanvas(x, y, "tree"));
      [[9,2],[10,2],[9,3],[10,3]].forEach(([x, y]) => this.drawTileToQuadCanvas(x, y, "lake"));
      [[5,4],[6,4],[7,4]].forEach(([x, y]) => this.drawTileToQuadCanvas(x, y, "house"));
      this.notify("Built a 3D Eco Park district. Save or inspect the quadtree!");
    } else if (mode === "industrial") {
      for (let x = 2; x <= 13; x++) this.drawTileToQuadCanvas(x, 8, "road");
      for (let y = 5; y <= 11; y++) this.drawTileToQuadCanvas(8, y, "road");
      [[5,6],[6,6],[7,6],[9,6],[10,6],[6,9],[7,9],[9,9],[10,9]].forEach(([x, y]) =>
        this.drawTileToQuadCanvas(x, y, "building"));
      this.notify("Built a 3D Downtown Tower district. Notice only affected tiles changed!");
    } else if (mode === "harbor") {
      for (let x = 10; x <= 14; x++) for (let y = 10; y <= 14; y++) this.drawTileToQuadCanvas(x, y, "lake");
      for (let x = 9; x <= 14; x++) this.drawTileToQuadCanvas(x, 9, "road");
      [[10,8],[11,8],[12,8],[13,8]].forEach(([x, y]) => this.drawTileToQuadCanvas(x, y, "house"));
      this.notify("Carved a Waterfront Canal & villas!");
    } else if (mode === "farm") {
      for (let x = 1; x <= 5; x++) { this.drawTileToQuadCanvas(x, 2, "farm"); this.drawTileToQuadCanvas(x, 3, "farm"); }
      for (let x = 1; x <= 6; x++) this.drawTileToQuadCanvas(x, 4, "road");
      this.drawTileToQuadCanvas(6, 2, "house");
      this.drawTileToQuadCanvas(6, 3, "tree");
      this.notify("Built a Township Farmstead with barns, silos & crop fields!");
    } else {
      for (let x = 2; x <= 6; x++) { this.drawTileToQuadCanvas(x, 12, "road"); this.drawTileToQuadCanvas(x, 13, "house"); }
      [[2,11],[3,11],[5,11],[6,11]].forEach(([x, y]) => this.drawTileToQuadCanvas(x, y, "house"));
      [[4,11],[4,14]].forEach(([x, y]) => this.drawTileToQuadCanvas(x, y, "tree"));
      this.notify("Built a Suburban Villa block!");
    }
    this.changed();
  }

  highlight(region) {
    this.highlightRegion = region || null;
  }
};
