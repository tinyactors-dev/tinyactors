// Draws every ant on the GPU: one point per ant, which the fragment shader
// turns into the rigged ant's sprite (sprites.mjs), rotated to the ant's
// heading and stepping through its walk while it moves. The ants' trips live
// in two float textures, a texel per ant in each: (x0, y0, x1, y1) and
// (t0, t1, look, -). A message from the worker uploads only the trips that
// changed and scatters them into the textures in one draw of points; the
// frame reads them by the ant's index. So drawing costs the CPU nothing per
// ant, and an update costs what changed, not the population.
//
// createRenderer() answers null where WebGL2 or float render targets are
// missing; page.mjs then draws dots on a 2D canvas.

import { WIDTH, HEIGHT } from './world.mjs';
import { CELL, COLUMNS, EXTENT, FRAMES, ROWS, SPEEDS } from './sprites.mjs';
import { STRIDE_BASE, STRIDE_LIMIT, STRIDE_PER_SPEED } from './kinematics.mjs';

const SIDE = 2048; // texels a row of the trip textures

const SCATTER_VERTEX = `#version 300 es
in float slot; in vec4 a; in vec3 b;
out vec4 va; out vec4 vb;
uniform vec2 size;
void main() {
  vec2 texel = vec2(mod(slot, size.x), floor(slot / size.x)) + 0.5;
  gl_Position = vec4(texel / size * 2.0 - 1.0, 0.0, 1.0);
  gl_PointSize = 1.0;
  va = a; vb = vec4(b, 0.0);
}`;
const SCATTER_FRAGMENT = `#version 300 es
precision highp float;
in vec4 va; in vec4 vb;
layout(location = 0) out vec4 outA;
layout(location = 1) out vec4 outB;
void main() { outA = va; outB = vb; }`;

function drawVertex(quads) {
  const edges = SPEEDS.slice(1).map((speed, i) => ((speed + SPEEDS[i]) / 2).toFixed(2));
  return `#version 300 es
precision highp float;
uniform highp sampler2D tripsA, tripsB;
uniform float time, size, scale, pointSize;
uniform int focused;
uniform vec2 field, origin, sprite;
out vec2 uv;
flat out float angle;
flat out int frame, row;
void main() {
  int slot = ${quads ? 'gl_InstanceID' : 'gl_VertexID'};
  ivec2 texel = ivec2(slot % ${SIDE}, slot / ${SIDE});
  vec4 a = texelFetch(tripsA, texel, 0), b = texelFetch(tripsB, texel, 0);
  if (slot == focused || b.z < 0.5) { gl_Position = vec4(2.0, 2.0, 0.0, 1.0); gl_PointSize = 0.0; return; }
  vec2 way = a.zw - a.xy;
  float span = b.y - b.x;
  float f = span > 0.0 ? clamp((time - b.x) / span, 0.0, 1.0) : 1.0;
  vec2 seen = (a.xy + way * f - origin) * scale;
  vec2 centered = seen / field;
  angle = atan(way.y, way.x) + 1.570796327;
  ${quads ? `
    // A clipped, rotated quad at close range. It has no hardware point limit.
    uv = vec2(float(gl_VertexID % 2), float(gl_VertexID / 2));
    vec2 p = uv - 0.5;
    float c = cos(angle), s = sin(angle);
    centered += vec2(c * p.x - s * p.y, s * p.x + c * p.y) * sprite / field;
  ` : `gl_PointSize = pointSize;`}
  gl_Position = vec4(centered.x * 2.0 - 1.0, 1.0 - centered.y * 2.0, 0.0, 1.0);
  float distance = length(way);
  float speed = span > 0.0 ? distance / (span * size) : 0.0;
  float stride = min(${STRIDE_LIMIT.toFixed(1)}, ${STRIDE_BASE} + ${STRIDE_PER_SPEED} * speed) * size;
  float phase = fract(b.z) * 8.0 + distance * f / stride;
  frame = distance > 0.5 && span > 0.0 ? 1 + int(mod(phase, 2.0) * ${(FRAMES / 2).toFixed(1)}) : 0;
  int speedRow = speed < ${edges[0]} ? 0 : speed < ${edges[1]} ? 1 : speed < ${edges[2]} ? 2 : 3;
  row = (int(b.z) - 1) * ${SPEEDS.length} + speedRow;
}`;
}

function drawFragment(quads) {
  return `#version 300 es
precision highp float;
uniform sampler2D atlas;
in vec2 uv;
flat in float angle;
flat in int frame, row;
out vec4 color;
void main() {
  ${quads ? 'vec2 samplePoint = uv;' : `
    // The point fits a rotated square, unlike the sprite sampled inside it.
    vec2 p = (gl_PointCoord - 0.5) * 1.41421356;
    float c = cos(angle), s = sin(angle);
    vec2 samplePoint = vec2(c * p.x + s * p.y, -s * p.x + c * p.y) + 0.5;
    if (any(lessThan(samplePoint, vec2(0.0))) || any(greaterThan(samplePoint, vec2(1.0)))) discard;
  `}
  vec2 cell = (vec2(0.5) + samplePoint * ${(CELL - 1).toFixed(1)}) / ${CELL.toFixed(1)};
  color = texture(atlas, (vec2(float(frame), float(row)) + cell) / vec2(${COLUMNS.toFixed(1)}, ${ROWS.toFixed(1)}));
  if (color.a < 0.075) discard;
}`;
}

export function createRenderer(canvas, population, atlasCanvas, { allowSoftware = false } = {}) {
  const gl = canvas.getContext('webgl2', { premultipliedAlpha: true, antialias: false });
  if (!gl || !gl.getExtension('EXT_color_buffer_float') || (!allowSoftware && software(gl))) return null;
  const rows = Math.ceil(population / SIDE);

  const trips = [0, 1].map(() => {
    const texture = gl.createTexture();
    gl.bindTexture(gl.TEXTURE_2D, texture);
    gl.texStorage2D(gl.TEXTURE_2D, 1, gl.RGBA32F, SIDE, rows);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
    return texture;
  });
  const framebuffer = gl.createFramebuffer();
  gl.bindFramebuffer(gl.FRAMEBUFFER, framebuffer);
  gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, trips[0], 0);
  gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT1, gl.TEXTURE_2D, trips[1], 0);
  gl.drawBuffers([gl.COLOR_ATTACHMENT0, gl.COLOR_ATTACHMENT1]);
  if (gl.checkFramebufferStatus(gl.FRAMEBUFFER) !== gl.FRAMEBUFFER_COMPLETE) return null;
  gl.viewport(0, 0, SIDE, rows);
  gl.clearBufferfv(gl.COLOR, 0, [0, 0, 0, 0]);
  gl.clearBufferfv(gl.COLOR, 1, [0, 0, 0, 0]);
  gl.bindFramebuffer(gl.FRAMEBUFFER, null);

  const atlas = gl.createTexture();
  gl.bindTexture(gl.TEXTURE_2D, atlas);
  gl.pixelStorei(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL, false);
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, atlasCanvas);
  gl.generateMipmap(gl.TEXTURE_2D);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR_MIPMAP_LINEAR);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);

  const scatter = program(gl, SCATTER_VERTEX, SCATTER_FRAGMENT);
  const draws = [false, true].map((quads) => {
    const shader = program(gl, drawVertex(quads), drawFragment(quads));
    const uniforms = Object.fromEntries(
      ['tripsA', 'tripsB', 'atlas', 'time', 'focused', 'size', 'field', 'origin', 'scale', 'pointSize', 'sprite']
        .map((name) => [name, gl.getUniformLocation(shader, name)]),
    );
    return { shader, uniforms };
  });
  const deltaBuffer = gl.createBuffer();
  const scatterVAO = gl.createVertexArray();
  gl.bindVertexArray(scatterVAO);
  gl.bindBuffer(gl.ARRAY_BUFFER, deltaBuffer);
  // A delta is [slot, x0, y0, x1, y1, t0, t1, look] per ant (world.mjs, delta()).
  const attribute = (name, size, offset) => {
    const at = gl.getAttribLocation(scatter, name);
    gl.enableVertexAttribArray(at);
    gl.vertexAttribPointer(at, size, gl.FLOAT, false, 32, offset);
  };
  attribute('slot', 1, 0);
  attribute('a', 4, 4); // x0, y0, x1, y1
  attribute('b', 3, 20); // t0, t1, look
  gl.bindVertexArray(null);
  const drawVAO = gl.createVertexArray();
  const maxPoint = gl.getParameter(gl.ALIASED_POINT_SIZE_RANGE)[1];

  let focused = -1;
  return {
    focus(slot) { focused = slot ?? -1; },
    kind: 'webgl',
    /** Writes the changed trips into the textures. */
    apply(delta) {
      if (delta.length === 0) return;
      gl.bindBuffer(gl.ARRAY_BUFFER, deltaBuffer);
      gl.bufferData(gl.ARRAY_BUFFER, delta, gl.STREAM_DRAW);
      gl.useProgram(scatter);
      gl.bindVertexArray(scatterVAO);
      gl.uniform2f(gl.getUniformLocation(scatter, 'size'), SIDE, rows);
      gl.bindFramebuffer(gl.FRAMEBUFFER, framebuffer);
      gl.viewport(0, 0, SIDE, rows);
      gl.disable(gl.BLEND);
      gl.drawArrays(gl.POINTS, 0, delta.length / 8);
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
      gl.bindVertexArray(null);
    },
    /** Draws every ant at simulated time `time` (seconds), through `view` ({left, top, scale}). */
    draw(time, antSize, view) {
      const width = canvas.width, height = canvas.height;
      gl.viewport(0, 0, width, height);
      gl.clearColor(0, 0, 0, 0);
      gl.clear(gl.COLOR_BUFFER_BIT);
      const sprite = antSize * view.scale * EXTENT;
      const pointSize = sprite * width / WIDTH * Math.SQRT2;
      const quads = pointSize > maxPoint;
      const { shader, uniforms } = draws[Number(quads)];
      gl.useProgram(shader);
      gl.bindVertexArray(drawVAO);
      gl.enable(gl.BLEND);
      gl.blendFuncSeparate(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA, gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
      gl.activeTexture(gl.TEXTURE0);
      gl.bindTexture(gl.TEXTURE_2D, trips[0]);
      gl.activeTexture(gl.TEXTURE1);
      gl.bindTexture(gl.TEXTURE_2D, trips[1]);
      gl.activeTexture(gl.TEXTURE2);
      gl.bindTexture(gl.TEXTURE_2D, atlas);
      gl.uniform1i(uniforms.tripsA, 0);
      gl.uniform1i(uniforms.tripsB, 1);
      gl.uniform1i(uniforms.atlas, 2);
      gl.uniform1f(uniforms.time, time);
      gl.uniform1i(uniforms.focused, focused);
      gl.uniform1f(uniforms.size, antSize);
      gl.uniform2f(uniforms.field, WIDTH, HEIGHT);
      gl.uniform2f(uniforms.origin, view.left, view.top);
      gl.uniform1f(uniforms.scale, view.scale);
      if (quads) {
        gl.uniform2f(uniforms.sprite, sprite, sprite);
        gl.drawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, population);
      } else {
        gl.uniform1f(uniforms.pointSize, pointSize);
        gl.drawArrays(gl.POINTS, 0, population);
      }
      gl.bindVertexArray(null);
    },
    destroy() {
      gl.getExtension('WEBGL_lose_context')?.loseContext();
    },
  };
}

// A browser without a GPU to use (a virtual machine, a blocked driver) runs
// WebGL on the CPU, slower than the 2D canvas's dots: those draw instead.
function software(gl) {
  const info = gl.getExtension('WEBGL_debug_renderer_info');
  const name = info ? `${gl.getParameter(info.UNMASKED_RENDERER_WEBGL)}` : '';
  if (/swiftshader|llvmpipe|softpipe|software/i.test(name)) {
    gl.getExtension('WEBGL_lose_context')?.loseContext();
    return true;
  }
  return false;
}

function program(gl, vertexSource, fragmentSource) {
  const shader = (type, source) => {
    const s = gl.createShader(type);
    gl.shaderSource(s, source);
    gl.compileShader(s);
    if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) throw new Error(gl.getShaderInfoLog(s));
    return s;
  };
  const p = gl.createProgram();
  gl.attachShader(p, shader(gl.VERTEX_SHADER, vertexSource));
  gl.attachShader(p, shader(gl.FRAGMENT_SHADER, fragmentSource));
  gl.linkProgram(p);
  if (!gl.getProgramParameter(p, gl.LINK_STATUS)) throw new Error(gl.getProgramInfoLog(p));
  return p;
}
