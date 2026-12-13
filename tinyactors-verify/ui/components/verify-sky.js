// <verify-sky>: the background, drawn by a fragment shader: a nebula and two
// layers of far stars that move with the camera at their own depth, and the
// glow of every star and busy planet, which flares when it takes a step.
// view.glows: [{ x, y, r, heat, color: [r, g, b] }] in screen pixels.
const MAX = 32;
const VERTEX = `attribute vec2 p; void main() { gl_Position = vec4(p, 0.0, 1.0); }`;
const FRAGMENT = `
precision highp float;
uniform vec2 size; uniform vec3 cam; uniform float time;
uniform vec4 bodies[${MAX}]; uniform vec3 colors[${MAX}]; uniform int count;
float hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float noise(vec2 p) {
  vec2 i = floor(p), f = fract(p); f = f * f * (3.0 - 2.0 * f);
  return mix(mix(hash(i), hash(i + vec2(1, 0)), f.x), mix(hash(i + vec2(0, 1)), hash(i + vec2(1, 1)), f.x), f.y);
}
float fbm(vec2 p) { float v = 0.0, a = 0.5; for (int i = 0; i < 5; i++) { v += a * noise(p); p *= 2.03; a *= 0.5; } return v; }
float stars(vec2 p, float density) {
  vec2 c = floor(p); vec2 f = fract(p) - 0.5;
  float h = hash(c); if (h > density) return 0.0;
  vec2 o = vec2(hash(c + 7.3), hash(c + 3.1)) - 0.5;
  float d = length(f - o * 0.7);
  return smoothstep(0.06, 0.0, d) * (0.4 + 0.6 * hash(c + 1.7));
}
void main() {
  vec2 px = vec2(gl_FragCoord.x, size.y - gl_FragCoord.y);
  vec2 uv = (px - size * 0.5) / size.y;
  float zoom = pow(cam.z, 0.25);
  vec2 far = uv / zoom + cam.xy * 0.00012;
  float n = fbm(far * 2.2);
  float n2 = fbm(far * 4.0 - 3.7);
  vec3 col = vec3(0.012, 0.016, 0.035);
  col += vec3(0.10, 0.06, 0.22) * smoothstep(0.35, 0.9, n) * 0.9;
  col += vec3(0.02, 0.10, 0.16) * smoothstep(0.45, 0.95, n2) * 0.8;
  col += vec3(0.75, 0.8, 1.0) * stars((uv / pow(cam.z, 0.12) + cam.xy * 0.00005) * 70.0, 0.08) * 0.55;
  col += vec3(1.0, 0.95, 0.9) * stars((uv / pow(cam.z, 0.3) + cam.xy * 0.0002) * 28.0, 0.05) * 0.8;
  for (int i = 0; i < ${MAX}; i++) {
    if (i >= count) break;
    vec4 b = bodies[i];
    float d = length(px - b.xy) / max(b.z, 1.0);
    float glow = exp(-d * 1.6) * (0.28 + b.w * 0.9) + exp(-d * 0.45) * 0.05 * (1.0 + b.w);
    col += colors[i] * glow;
  }
  col = 1.0 - exp(-col * 1.4);
  gl_FragColor = vec4(pow(col, vec3(0.92)), 1.0);
}`;

class VerifySky extends HTMLElement {
  connectedCallback() {
    this.canvas = document.createElement('canvas');
    this.append(this.canvas);
    const gl = this.canvas.getContext('webgl', { antialias: false, premultipliedAlpha: false });
    if (!gl) return this.classList.add('flat');
    const shader = (type, source) => { const s = gl.createShader(type); gl.shaderSource(s, source); gl.compileShader(s); if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) console.error(gl.getShaderInfoLog(s)); return s; };
    const program = gl.createProgram();
    gl.attachShader(program, shader(gl.VERTEX_SHADER, VERTEX));
    gl.attachShader(program, shader(gl.FRAGMENT_SHADER, FRAGMENT));
    gl.linkProgram(program);
    gl.useProgram(program);
    gl.bindBuffer(gl.ARRAY_BUFFER, gl.createBuffer());
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 3, -1, -1, 3]), gl.STATIC_DRAW);
    const p = gl.getAttribLocation(program, 'p');
    gl.enableVertexAttribArray(p);
    gl.vertexAttribPointer(p, 2, gl.FLOAT, false, 0, 0);
    const u = (name) => gl.getUniformLocation(program, name);
    this.gl = gl;
    this.u = { size: u('size'), cam: u('cam'), time: u('time'), bodies: u('bodies'), colors: u('colors'), count: u('count') };
    this.bodies = new Float32Array(MAX * 4);
    this.colors = new Float32Array(MAX * 3);
  }

  render({ camera, glows, now, dpr }) {
    const { gl, u } = this;
    if (!gl) return;
    // the nebula is soft: half resolution is enough, and cheap
    const scale = Math.min(dpr, 1.25) * 0.6;
    const w = Math.round(camera.w * scale); const h = Math.round(camera.h * scale);
    if (this.canvas.width !== w || this.canvas.height !== h) { this.canvas.width = w; this.canvas.height = h; gl.viewport(0, 0, w, h); }
    const n = Math.min(MAX, glows.length);
    // drawn again only when something it shows changed: the camera at once, a glow's pulse at most every 50 ms;
    // an idle picture costs nothing
    const view = `${w} ${h} ${camera.x.toFixed(1)} ${camera.y.toFixed(1)} ${camera.s.toFixed(4)}`;
    const lights = glows.slice(0, n).map((g) => `${g.x | 0},${g.y | 0},${g.r | 0},${g.heat.toFixed(2)}`).join(';');
    if (view === this.view && (lights === this.lights || now - this.drawn < 50)) return;
    this.view = view; this.lights = lights; this.drawn = now;
    for (let i = 0; i < n; i++) {
      const g = glows[i];
      this.bodies.set([g.x * scale, g.y * scale, g.r * scale, g.heat], i * 4);
      this.colors.set(g.color, i * 3);
    }
    gl.uniform2f(u.size, w, h);
    gl.uniform3f(u.cam, camera.x, camera.y, camera.s);
    gl.uniform1f(u.time, now / 1000);
    gl.uniform4fv(u.bodies, this.bodies);
    gl.uniform3fv(u.colors, this.colors);
    gl.uniform1i(u.count, n);
    gl.drawArrays(gl.TRIANGLES, 0, 3);
  }
}
customElements.define('verify-sky', VerifySky);
