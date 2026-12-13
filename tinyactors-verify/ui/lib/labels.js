// Names that never sit on each other or on a body. Each frame, every name the
// picture would show is a box with a priority (what the reader looks at first:
// the body in focus or on a finding's path, then what just acted, then the
// rest); greedily, highest first, a name takes its place under its body, else
// beside it or above it, and a name with no free place is hidden. Bodies are
// obstacles too, so a name never covers another body's disc.
//
//   const layout = new Labels();
//   layout.body(x, y, r)                         // a disc no name may cover
//   layout.name({ x, y, r, w, h, priority, set }) // set(dx, dy, shown) places it
//   layout.place()

const PAD = 3;
const overlaps = (a, b) => a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1;

export class Labels {
  bodies = [];
  names = [];
  body(x, y, r) { if (r > 2) this.bodies.push({ x0: x - r, x1: x + r, y0: y - r, y1: y + r }); }
  // a box no name may cover (what a body holds, beside it)
  box(x0, y0, x1, y1) { this.bodies.push({ x0, y0, x1, y1, box: true }); }
  name(n) { this.names.push(n); }
  place() {
    const taken = [];
    this.names.sort((a, b) => b.priority - a.priority);
    for (const n of this.names) {
      // the places a name may take, in order: under, right, left, above (offsets of its box's centre-top from the body)
      const gap = n.r + 5;
      const side = n.r + 6 + n.w / 2;
      const places = [[0, gap], [side, -n.h / 2], [-side, -n.h / 2], [0, -gap - n.h], [side * 0.8, gap - 2], [-side * 0.8, gap - 2], [side * 0.8, -gap - n.h + 2], [-side * 0.8, -gap - n.h + 2], [0, gap + n.h + 2]];
      let chosen;
      for (const [dx, dy] of places) {
        const box = { x0: n.x + dx - n.w / 2 - PAD, x1: n.x + dx + n.w / 2 + PAD, y0: n.y + dy - PAD, y1: n.y + dy + n.h + PAD };
        if (taken.some((t) => overlaps(t, box))) continue;
        if (this.bodies.some((b) => overlaps(b, box) && (b.box || !(Math.abs((b.x0 + b.x1) / 2 - n.x) < 1 && Math.abs((b.y0 + b.y1) / 2 - n.y) < 1)))) continue;
        chosen = { dx, dy, box };
        break;
      }
      if (chosen) { taken.push(chosen.box); n.set(chosen.dx, chosen.dy, true); } else n.set(0, 0, false);
    }
    this.bodies = []; this.names = [];
  }
}
