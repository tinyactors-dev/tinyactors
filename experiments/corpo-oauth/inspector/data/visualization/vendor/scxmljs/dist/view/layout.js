/**
 * Hierarchical layout for `<scxml-view>`: the whole chart at once, as nested
 * boxes with orthogonal transition routes. Pure and deterministic — no DOM, no
 * randomness — so it is unit-testable and the same chart always looks the same.
 *
 * Per container (the root, compound states), children are arranged with a
 * layered (Sugiyama-style) layout of the transitions between them:
 *   1. transitions between descendants of two different children are lifted to
 *      an edge between those children;
 *   2. cycles are broken by a greedy feedback arc set that starts from the
 *      initial child (document order breaks ties); the back edges are routed
 *      separately;
 *   3. layers by longest path; edges spanning several layers get dummy nodes
 *      that reserve a corridor through the layers in between;
 *   4. crossings are reduced with barycentre sweeps (the best order wins);
 *   5. positions: layers side by side (gaps sized for labels and bend channels),
 *      nodes aligned towards the centre of their neighbours.
 * Parallel states arrange their regions in a grid. Containers size themselves
 * around their content, bottom-up.
 *
 * Routing: forward edges leave the source box on its far side, carry their
 * label in the gap after the source's layer, bend in a channel of their own and
 * enter the target box on its near side; back edges leave downwards, run along
 * a lane below the container's content and come back up. Everything is computed
 * in a canonical orientation (layers along +x) and transposed for `direction:
 * "down"`.
 */
import { isCompound } from "../model.js";
const DEFAULT_SPACING = { node: 18, layer: 44, padding: 14, edge: 10, label: 6 };
const INITIAL_DOT = 10;
/** how far a self loop reaches past its box, in edge spacings */
const SELF_OUT = 1.6;
/** down: how wide a box may grow to put the labels of its outgoing edges side by side */
const LABEL_ROW = 320;
// ───────────────────────────────── helpers ─────────────────────────────────
const within = (s, ancestor) => {
    for (let n = s; n; n = n.parent)
        if (n === ancestor)
            return true;
    return false;
};
/** The child of `c` on the way down to `s` (s itself when s is a child), or undefined. */
const childOf = (c, s) => {
    let n = s;
    while (n && n.parent !== c)
        n = n.parent;
    return n ?? undefined;
};
const isContainerNode = (s) => s.kind === "scxml" || s.kind === "parallel" || isCompound(s);
// canonical ⇄ real: canonical x runs along the layers
const tp = (p, down) => (down ? { x: p.y, y: p.x } : p);
const tr = (r, down) => (down ? { x: r.y, y: r.x, w: r.h, h: r.w } : r);
// ─────────────────────────────── the layout ───────────────────────────────
/**
 * Lay out a whole chart (usually `model.root`) as nested boxes with
 * orthogonal edges. Pure and deterministic: no DOM, no randomness. This is
 * what `<scxml-view>` draws; hosts can use it to draw charts themselves.
 */
export function layoutChart(root, opts) {
    const direction = opts.direction ?? "right";
    const down = direction === "down";
    const sp = { ...DEFAULT_SPACING, ...opts.spacing };
    const collapsed = opts.collapsed ?? new Set();
    // hidden: inside a collapsed container
    const drawn = (s) => {
        let top = s;
        for (let n = s.parent; n; n = n.parent)
            if (collapsed.has(n))
                top = n;
        return top;
    };
    const isLeafBox = (s) => !isContainerNode(s) || collapsed.has(s);
    /** Visible children of an expanded container: states, then history pseudo-states. */
    const kidsOf = (c) => (c.kind === "parallel" ? c.children : [...c.children, ...c.history]);
    // every transition, grouped by the container that routes it (filled while lifting)
    const transitions = [];
    const all = [];
    const portals = opts.portals ?? new Set();
    const walk = (s) => {
        all.push(s);
        for (const t of s.transitions)
            if (!portals.has(t))
                transitions.push(t);
        for (const k of [...s.children, ...s.history])
            walk(k);
    };
    walk(root);
    const infos = new Map();
    /** drawn as a loop on its own box (see routeEdges) */
    const selfLoop = (t, target) => t.source === target && drawn(target) === target;
    const labelAlong = (t) => {
        const l = opts.labelSize(t);
        return (down ? l.h : l.w) + 2 * sp.label;
    };
    /** Lay out a container's children; returns its real size. Leaves just measure. */
    const layout = (c) => {
        if (isLeafBox(c))
            return opts.measure(c, collapsed.has(c));
        const head = opts.measure(c, false);
        const kids = kidsOf(c);
        const sizes = new Map(kids.map((k) => [k, layout(k)]));
        const info = {
            state: c,
            kind: c.kind === "scxml" ? "root" : c.kind === "parallel" ? "parallel" : "compound",
            size: { w: 0, h: 0 },
            header: c.kind === "scxml" ? 0 : head.h,
            content: { x: sp.padding, y: (c.kind === "scxml" ? 0 : head.h) + sp.padding },
            nodes: new Map(),
            initialPad: 0,
            layers: [],
            layerX: [],
            layerW: [],
            canonW: 0,
            canonH: 0,
            chains: new Map(),
            reversed: new Set(),
            lanes: 0,
            laneTop: 0,
            gapLabel: [],
            gapChannels: [],
            leftMargin: 0,
            rightMargin: 0,
        };
        infos.set(c, info);
        let contentReal;
        if (c.kind === "parallel")
            contentReal = arrangeRegions(info, kids, sizes);
        else
            contentReal = arrangeLayers(info, kids, sizes);
        const minW = c.kind === "scxml" ? 0 : head.w;
        info.size = {
            w: Math.max(minW, contentReal.w) + 2 * sp.padding,
            h: info.header + contentReal.h + 2 * sp.padding,
        };
        return info.size;
    };
    /** Parallel regions side by side in a grid (real orientation). */
    const arrangeRegions = (info, kids, sizes) => {
        // regions stack across the layer direction (each region is itself a chain along it);
        // many regions wrap into a grid
        const n = kids.length;
        const stack = n <= 4 ? n : Math.ceil(Math.sqrt(n));
        let cols = down ? stack : Math.ceil(n / stack);
        // down, in a narrow space: fewer columns (the regions then stack, as rows)
        const gridW = (c) => Array.from({ length: c }, (_, ci) => Math.max(0, ...kids.filter((_, i) => i % c === ci).map((k) => sizes.get(k).w))).reduce((a, b) => a + b, 0) +
            sp.node * (c - 1);
        if (down && opts.maxWidth)
            while (cols > 1 && gridW(cols) + 2 * sp.padding > opts.maxWidth)
                cols--;
        const rows = Math.ceil(n / cols);
        const colW = Array.from({ length: cols }, (_, ci) => Math.max(0, ...kids.filter((_, i) => i % cols === ci).map((k) => sizes.get(k).w)));
        const rowH = Array.from({ length: rows }, (_, ri) => Math.max(0, ...kids.filter((_, i) => Math.floor(i / cols) === ri).map((k) => sizes.get(k).h)));
        kids.forEach((k, i) => {
            const ci = i % cols;
            const ri = Math.floor(i / cols);
            const x = colW.slice(0, ci).reduce((a, b) => a + b + sp.node, 0);
            const y = rowH.slice(0, ri).reduce((a, b) => a + b + sp.node, 0);
            // regions fill their grid cell, so the dashed separators line up
            const s = sizes.get(k);
            local.set(k, { x, y, w: Math.max(s.w, colW[ci]), h: Math.max(s.h, rowH[ri]) });
        });
        // transitions between regions run along lanes below the grid
        let lanes = 0;
        for (const t of transitions) {
            if (!within(t.source, info.state))
                continue;
            const a = childOf(info.state, drawn(t.source));
            for (const target of t.targets) {
                const b = within(target, info.state) ? childOf(info.state, drawn(target)) : undefined;
                if (a && b && a !== b)
                    lanes++;
            }
        }
        info.lanes = lanes;
        return {
            w: colW.reduce((a, b) => a + b, 0) + sp.node * (cols - 1),
            h: rowH.reduce((a, b) => a + b, 0) + sp.node * (rows - 1) + (lanes ? (lanes + 1) * sp.edge : 0),
        };
    };
    /** Real position (relative to the parent's content origin) and final size of every non-root box. */
    const local = new Map();
    const arrangeLayers = (info, kids, sizes) => {
        const c = info.state;
        let nextId = 0;
        const mk = (kind, w, h, state) => ({
            id: nextId++,
            state,
            kind,
            w,
            h,
            layer: 0,
            order: 0,
            x: 0,
            y: 0,
        });
        for (const k of kids) {
            const s = sizes.get(k);
            const canon = down ? { w: s.h, h: s.w } : s;
            info.nodes.set(k, mk("state", canon.w, canon.h, k));
        }
        const initialTargets = c.initial?.targets.map((t) => childOf(c, t)).filter((t) => !!t && info.nodes.has(t)) ?? [];
        // 1. lift transitions to edges between children
        const weights = new Map();
        const addEdge = (a, b) => {
            const key = `${a.id}→${b.id}`;
            const e = weights.get(key);
            if (e)
                e.weight++;
            else
                weights.set(key, { from: a, to: b, weight: 1 });
        };
        for (const t of transitions) {
            if (!within(t.source, c) || t.source === c)
                continue;
            const a = childOf(c, drawn(t.source));
            for (const target of t.targets) {
                if (!within(target, c) || target === c)
                    continue;
                const b = childOf(c, drawn(target));
                if (a && b && a !== b)
                    addEdge(info.nodes.get(a), info.nodes.get(b));
            }
        }
        const edges = [...weights.values()];
        // 2. break cycles: a greedy feedback arc set (Eades, Lin & Smyth) on edge weights —
        //    sinks go last, sources first; within a cycle the initial child comes first (a
        //    chart reads from where it starts), then the node with the most (out − in) weight;
        //    document order breaks ties
        const stateNodes = [...info.nodes.values()];
        const order = stateNodes;
        const initialSet = new Set(initialTargets.map((t) => info.nodes.get(t)));
        const rank = feedbackArcOrder(stateNodes, edges, initialSet);
        const reversedEdges = new Set(edges.filter((e) => rank.get(e.from) > rank.get(e.to)));
        for (const e of reversedEdges)
            info.reversed.add(`${e.from.state?.id}→${e.to.state?.id}`);
        const dag = edges.filter((e) => !reversedEdges.has(e));
        // 3. layers: longest path
        const indeg = new Map(order.map((n) => [n, 0]));
        for (const e of dag)
            indeg.set(e.to, indeg.get(e.to) + 1);
        const queue = order.filter((n) => indeg.get(n) === 0);
        for (let i = 0; i < queue.length; i++) {
            const n = queue[i];
            for (const e of dag) {
                if (e.from !== n)
                    continue;
                e.to.layer = Math.max(e.to.layer, n.layer + 1);
                indeg.set(e.to, indeg.get(e.to) - 1);
                if (indeg.get(e.to) === 0)
                    queue.push(e.to);
            }
        }
        // a lone initial dot shouldn't cost a whole layer column of its own: keep it, it's small
        const layerCount = Math.max(0, ...order.map((n) => n.layer)) + 1;
        const layers = Array.from({ length: layerCount }, () => []);
        for (const n of order)
            layers[n.layer].push(n);
        // long edges → dummy chains (one per lifted pair, in layer order; reversed edges run backwards
        // through the same kind of corridor), same-layer edges need none
        const segments = [];
        for (const raw of edges) {
            if (raw.from.layer === raw.to.layer)
                continue;
            const e = raw.from.layer < raw.to.layer ? raw : { from: raw.to, to: raw.from, weight: raw.weight };
            if (e.to.layer - e.from.layer <= 1) {
                segments.push(e);
                continue;
            }
            const key = `${e.from.state?.id}→${e.to.state?.id}`;
            if (info.chains.has(key)) {
                const chain = info.chains.get(key);
                for (const d of chain)
                    d.h += sp.edge;
                continue;
            }
            const chain = [];
            let prev = e.from;
            for (let l = e.from.layer + 1; l < e.to.layer; l++) {
                const d = mk("dummy", 0, sp.edge * Math.min(3, e.weight));
                d.layer = l;
                layers[l].push(d);
                chain.push(d);
                segments.push({ from: prev, to: d, weight: e.weight });
                prev = d;
            }
            segments.push({ from: prev, to: e.to, weight: e.weight });
            info.chains.set(key, chain);
        }
        // 4. crossing reduction: barycentre sweeps, keep the best
        layers.forEach((layer) => {
            layer.forEach((n, i) => {
                n.order = i;
            });
        });
        const up = new Map();
        const dn = new Map();
        for (const s of segments) {
            (dn.get(s.from) ?? dn.set(s.from, []).get(s.from)).push(s);
            (up.get(s.to) ?? up.set(s.to, []).get(s.to)).push(s);
        }
        const countCrossings = () => {
            let n = 0;
            for (let l = 0; l + 1 < layers.length; l++) {
                const segs = segments.filter((s) => s.from.layer === l);
                for (let i = 0; i < segs.length; i++)
                    for (let j = i + 1; j < segs.length; j++) {
                        const a = segs[i];
                        const b = segs[j];
                        if ((a.from.order - b.from.order) * (a.to.order - b.to.order) < 0)
                            n += a.weight * b.weight;
                    }
            }
            return n;
        };
        const snapshot = () => layers.map((layer) => [...layer]);
        let best = snapshot();
        let bestCrossings = countCrossings();
        for (let sweep = 0; sweep < 8 && bestCrossings > 0; sweep++) {
            const forward = sweep % 2 === 0;
            const range = forward
                ? layers.map((_, i) => i).slice(1)
                : layers
                    .map((_, i) => i)
                    .slice(0, -1)
                    .reverse();
            for (const l of range) {
                const layer = layers[l];
                const bary = new Map();
                for (const n of layer) {
                    const ns = (forward ? up.get(n) : dn.get(n)) ?? [];
                    let sum = 0;
                    let w = 0;
                    for (const s of ns) {
                        sum += (forward ? s.from.order : s.to.order) * s.weight;
                        w += s.weight;
                    }
                    bary.set(n, w ? sum / w : n.order);
                }
                layer.sort((p, q) => bary.get(p) - bary.get(q) || p.order - q.order);
                layer.forEach((n, i) => {
                    n.order = i;
                });
            }
            const c2 = countCrossings();
            if (c2 < bestCrossings) {
                bestCrossings = c2;
                best = snapshot();
            }
        }
        layers.splice(0, layers.length, ...best);
        layers.forEach((layer) => {
            layer.forEach((n, i) => {
                n.order = i;
            });
        });
        info.layers = layers;
        // boxes sending several labelled edges forward grow so every label gets its own port. Across
        // the layers that costs a label's height when they run right, but its whole width when they run
        // down: then a box grows only up to LABEL_ROW (or its own width), and the labels that don't fit
        // side by side stack in the gap below it instead (5a)
        const outgoing = new Map();
        for (const t of transitions) {
            if (!within(t.source, c) || t.source === c)
                continue;
            const from = drawn(t.source);
            if (from.parent !== c)
                continue; // only edges leaving the child box itself
            const a = info.nodes.get(from);
            const l = opts.labelSize(t);
            for (const target of t.targets) {
                if (!within(target, c) || target === c)
                    continue;
                const b = childOf(c, drawn(target));
                // forward edges and self loops each take a port slot as wide as their label on the far side
                const loop = b === from && selfLoop(t, target);
                if (b && (loop || (b !== from && info.nodes.get(b).layer > a.layer)))
                    outgoing.set(a, (outgoing.get(a) ?? 0) + (down ? l.w : l.h) + sp.label + (loop ? sp.edge : 0));
            }
        }
        /** down: how many rows the labels leaving each box need */
        const labelRows = new Map();
        for (const [n, need] of outgoing) {
            const room = down ? Math.max(n.h, LABEL_ROW) : Number.POSITIVE_INFINITY;
            if (down && need + sp.label > room)
                labelRows.set(n, Math.ceil((need + sp.label) / room));
            const want = Math.min(need + sp.label, room);
            if (want > n.h)
                n.h = want;
        }
        // 5a. gaps between layers: room for labels (at the source side) and bend channels
        const gapLabel = Array.from({ length: Math.max(0, layers.length - 1) }, () => 0);
        const gapChannels = Array.from({ length: Math.max(0, layers.length - 1) }, () => 0);
        /** down: labels leaving a box that couldn't put them side by side stack, in rows */
        const stack = (_g, from, t) => labelAlong(t) * (labelRows.get(info.nodes.get(from)) ?? 1);
        for (const t of transitions) {
            if (!within(t.source, c) || t.source === c)
                continue;
            const a = childOf(c, drawn(t.source));
            for (const target of t.targets) {
                if (!within(target, c) || target === c)
                    continue;
                const b = childOf(c, drawn(target));
                if (!a || !b)
                    continue;
                const na = info.nodes.get(a);
                const nb = info.nodes.get(b);
                if (a === b) {
                    // a self loop reaches into the gap after its box, its label straddling the loop's far side
                    // (down: across the loop's far side; right: beside it)
                    if (selfLoop(t, target) && na.layer < layers.length - 1)
                        gapLabel[na.layer] = Math.max(gapLabel[na.layer], SELF_OUT * sp.edge + labelAlong(t) / (down ? 2 : 1));
                    continue;
                }
                if (nb.layer !== na.layer) {
                    // forward: label in the gap after the source; reversed: in the gap before it (it leaves backwards)
                    const lo = Math.min(na.layer, nb.layer);
                    const hi = Math.max(na.layer, nb.layer);
                    const lg = nb.layer > na.layer ? na.layer : na.layer - 1;
                    if (lg >= 0)
                        gapLabel[lg] = Math.max(gapLabel[lg], stack(lg, a, t));
                    for (let l = lo; l < hi; l++)
                        gapChannels[l]++;
                }
                else if (na.layer < layers.length - 1) {
                    // same layer: a short loop through the gap after it (or the right margin)
                    gapChannels[na.layer]++;
                    gapLabel[na.layer] = Math.max(gapLabel[na.layer], stack(na.layer, a, t));
                }
                else
                    info.rightMargin++;
            }
        }
        info.gapLabel = gapLabel;
        info.gapChannels = gapChannels;
        // the initial dot sits just before its target; targets in the first layer need room for it
        const initialPad = [...initialSet].some((n) => n.layer === 0) ? INITIAL_DOT + sp.edge * 1.6 : 0;
        info.initialPad = initialPad;
        let x = initialPad + (info.leftMargin ? (info.leftMargin + 1) * sp.edge : 0);
        for (let l = 0; l < layers.length; l++) {
            const w = Math.max(0, ...layers[l].map((n) => n.w));
            info.layerX.push(x);
            info.layerW.push(w);
            if (l < layers.length - 1)
                x += w + Math.max(sp.layer, gapLabel[l] + (gapChannels[l] + 1) * sp.edge);
            else
                x += w;
        }
        info.canonW = x + (info.rightMargin ? (info.rightMargin + 1) * sp.edge : 0);
        // 5b. positions across the layers: stack, then pull towards neighbours (order preserved)
        for (const layer of layers) {
            let y = 0;
            for (const n of layer) {
                n.y = y;
                y += n.h + (n.kind === "dummy" ? sp.edge : sp.node);
            }
        }
        const gapAfter = (n) => (n.kind === "dummy" ? sp.edge : sp.node);
        /** Move nodes to their desired spots where possible, keeping their order and never overlapping. */
        const settle = (layer, desired) => {
            let prevEnd = Number.NEGATIVE_INFINITY;
            for (const n of layer) {
                n.y = Math.max(desired.get(n) ?? n.y, prevEnd);
                prevEnd = n.y + n.h + gapAfter(n);
            }
        };
        const center = (n) => n.y + n.h / 2;
        for (let pass = 0; pass < 4; pass++) {
            const forward = pass % 2 === 0;
            const range = forward
                ? layers.map((_, i) => i).slice(1)
                : layers
                    .map((_, i) => i)
                    .slice(0, -1)
                    .reverse();
            for (const l of range) {
                const desired = new Map();
                for (const n of layers[l]) {
                    const ns = (forward ? up.get(n) : dn.get(n)) ?? [];
                    if (!ns.length)
                        continue;
                    let sum = 0;
                    let w = 0;
                    for (const s of ns) {
                        sum += center(forward ? s.from : s.to) * s.weight;
                        w += s.weight;
                    }
                    desired.set(n, sum / w - n.h / 2);
                }
                settle(layers[l], desired);
            }
        }
        // long-edge corridors: dummies lie on the straight line between their chain's ends
        for (const [key, chain] of info.chains) {
            const [fromId, toId] = key.split("→");
            const from = stateNodes.find((n) => n.state?.id === fromId);
            const to = stateNodes.find((n) => n.state?.id === toId);
            if (!from || !to)
                continue;
            const y0 = center(from);
            const y1 = center(to);
            chain.forEach((d, i) => {
                const f = (i + 1) / (chain.length + 1);
                d.y = y0 + (y1 - y0) * f - d.h / 2;
            });
        }
        for (const layer of layers) {
            if (!layer.some((n) => n.kind === "dummy"))
                continue;
            const desired = new Map(layer.map((n) => [n, n.y]));
            // keep the layer's order consistent with the new positions, then resolve overlaps
            layer.sort((p, q) => p.y + p.h / 2 - (q.y + q.h / 2) || p.order - q.order);
            layer.forEach((n, i) => {
                n.order = i;
            });
            settle(layer, desired);
        }
        const minY = Math.min(...layers.flat().map((n) => n.y));
        for (const n of layers.flat())
            n.y -= minY;
        // boxes start at the beginning of their layer (a short box beside a tall one doesn't float in
        // the middle of it); dummies keep to the middle, where the corridor runs
        for (const [l, layer] of layers.entries())
            for (const n of layer)
                n.x = info.layerX[l] + (n.kind === "dummy" ? (info.layerW[l] - n.w) / 2 : 0);
        info.canonH = Math.max(0, ...layers.flat().map((n) => n.y + n.h));
        const canonTotalH = info.canonH;
        for (const [k, n] of info.nodes) {
            const r = tr({ x: n.x, y: n.y, w: n.w, h: n.h }, down);
            local.set(k, r);
        }
        return down ? { w: canonTotalH, h: info.canonW } : { w: info.canonW, h: canonTotalH };
    };
    layout(root);
    // ── absolute rectangles (real) ──
    const boxes = [];
    const abs = new Map();
    const rootInfo = infos.get(root);
    const rootSize = rootInfo?.size ?? opts.measure(root, false);
    abs.set(root, { x: 0, y: 0, w: rootSize.w, h: rootSize.h });
    const place = (c, depth) => {
        const info = infos.get(c);
        const r = abs.get(c);
        const kind = c.kind === "scxml"
            ? "root"
            : collapsed.has(c)
                ? "collapsed"
                : c.kind === "parallel"
                    ? "parallel"
                    : c.kind === "final"
                        ? "final"
                        : c.kind === "history"
                            ? "history"
                            : c.parent?.kind === "parallel"
                                ? "region"
                                : isCompound(c)
                                    ? "compound"
                                    : "atomic";
        boxes.push({ node: c, kind, rect: r, header: info?.header ?? 0, depth });
        if (!info)
            return;
        for (const k of kidsOf(c)) {
            const l = local.get(k);
            const size = infos.get(k)?.size;
            // leaves keep their measured size; containers theirs; parallel regions fill their cell
            const w = c.kind === "parallel" ? l.w : (size?.w ?? l.w);
            const h = c.kind === "parallel" ? l.h : (size?.h ?? l.h);
            abs.set(k, { x: r.x + info.content.x + l.x, y: r.y + info.content.y + l.y, w, h });
            place(k, depth + 1);
        }
    };
    place(root, 0);
    const routed = routeEdges({ root, down, sp, opts, infos, abs, drawn, transitions, collapsed });
    return contain({
        width: rootSize.w,
        height: rootSize.h,
        direction,
        boxes,
        edges: routed.edges,
        initials: routed.initials,
        inside: routed.inside,
    });
}
/**
 * Edges routed around a container's outside, and their labels, can reach past the root's box:
 * move everything so nothing has a negative coordinate, and grow the size to hold it all.
 */
function contain(layout) {
    const xs = [0];
    const ys = [0];
    const xe = [layout.width];
    const ye = [layout.height];
    const rect = (r) => {
        xs.push(r.x);
        ys.push(r.y);
        xe.push(r.x + r.w);
        ye.push(r.y + r.h);
    };
    const point = (p, r = 0) => rect({ x: p.x - r, y: p.y - r, w: 2 * r, h: 2 * r });
    for (const e of layout.edges) {
        for (const p of e.points)
            point(p);
        if (e.label)
            rect(e.label);
    }
    for (const m of layout.initials)
        point(m.at, INITIAL_DOT / 2);
    const dx = -Math.min(...xs);
    const dy = -Math.min(...ys);
    if (dx === 0 && dy === 0 && Math.max(...xe) <= layout.width && Math.max(...ye) <= layout.height)
        return layout;
    const move = (p) => {
        p.x += dx;
        p.y += dy;
    };
    for (const b of layout.boxes)
        if (b.kind !== "root")
            move(b.rect);
    for (const e of layout.edges) {
        e.points.forEach(move);
        if (e.label)
            move(e.label);
    }
    for (const m of layout.initials) {
        move(m.at);
        m.points.forEach(move);
    }
    layout.width = Math.max(...xe) + dx;
    layout.height = Math.max(...ye) + dy;
    const root = layout.boxes.find((b) => b.kind === "root");
    if (root)
        root.rect = { x: 0, y: 0, w: layout.width, h: layout.height };
    return layout;
}
function routeEdges(ctx) {
    const { down, sp, infos, abs, drawn } = ctx;
    const R = (s) => tr(abs.get(s), down); // canonical rectangle
    const inside = new Map();
    const addInside = (s, t) => {
        const list = inside.get(s) ?? inside.set(s, []).get(s);
        if (!list.includes(t))
            list.push(t);
    };
    /** canonical origin of a container's content area */
    const contentOrigin = (c) => {
        const info = infos.get(c);
        const r = abs.get(c);
        return tp({ x: r.x + info.content.x, y: r.y + info.content.y }, down);
    };
    const layerOf = (c, child) => infos.get(c).nodes.get(child).layer;
    const labelCanon = (t) => {
        const l = ctx.opts.labelSize(t);
        return down ? { w: l.h, h: l.w } : l;
    };
    // ── 1. classify every (transition, target) pair ──
    const pending = [];
    for (const t of ctx.transitions) {
        const from = drawn(t.source);
        if (!t.targets.length) {
            addInside(from, t);
            continue;
        }
        for (const target of t.targets) {
            const to = drawn(target);
            const base = { transition: t, target, from, to, channels: new Map() };
            if (from === to) {
                if (t.source === target && !ctx.collapsed.has(from))
                    pending.push({ ...base, route: "self", container: from });
                else
                    addInside(from, t);
                continue;
            }
            if (within(from, to)) {
                pending.push({ ...base, route: "to-ancestor", container: to });
                continue;
            }
            if (within(to, from)) {
                pending.push({ ...base, route: "to-descendant", container: from });
                continue;
            }
            let c = from.parent;
            while (!within(to, c))
                c = c.parent;
            if (infos.get(c).kind === "parallel") {
                pending.push({ ...base, route: "regions", container: c });
                continue;
            }
            const a = layerOf(c, childOf(c, from));
            const b = layerOf(c, childOf(c, to));
            pending.push({ ...base, route: b > a ? "forward" : b < a ? "reversed" : "same", container: c });
        }
    }
    // ── 2. ports: attachments per box side, spread evenly, ordered by where the other end is ──
    const attachments = new Map();
    const attach = (box, side, key, room = 0) => {
        const a = { side, key, at: 0, room };
        const k = `${box.id}|${side}`;
        (attachments.get(k) ?? attachments.set(k, []).get(k)).push(a);
        return a;
    };
    const boxOf = new Map();
    const at = (box, side, key, room = 0) => {
        const a = attach(box, side, key, room);
        boxOf.set(a, box);
        return a;
    };
    const cy = (s) => R(s).y + R(s).h / 2;
    const cx = (s) => R(s).x + R(s).w / 2;
    for (const p of pending) {
        switch (p.route) {
            case "forward":
                // down, a label sits across its edge just below the port: its width is the room it needs
                p.start = at(p.from, "far", cy(p.to), down ? labelCanon(p.transition).h + sp.label : 0);
                p.end = at(p.to, "near", cy(p.from));
                break;
            case "reversed":
                p.start = at(p.from, "near", cy(p.to));
                p.end = at(p.to, "far", cy(p.from));
                break;
            case "same":
                p.start = at(p.from, "far", cy(p.to));
                p.end = at(p.to, "far", cy(p.from));
                break;
            case "regions":
                p.start = at(p.from, "bottom", cx(p.to));
                p.end = at(p.to, "bottom", cx(p.from));
                break;
            case "to-ancestor":
                p.start = at(p.from, "far", cy(p.from));
                break;
            case "to-descendant":
                p.end = at(p.to, "near", Number.NEGATIVE_INFINITY);
                break;
            case "self":
                // one slot on the far side, wide enough for the label to sit on the loop
                p.start = at(p.from, "far", cy(p.from), labelCanon(p.transition).h + sp.label + sp.edge);
                p.start.loop = true;
                break;
        }
    }
    /** where an edge between sibling boxes reaches the box on the later layer: level with the port it
     *  leaves from, or with the last dummy of its corridor */
    const arrives = new Map();
    for (const p of pending) {
        if (p.route !== "forward" && p.route !== "reversed")
            continue;
        const fwd = p.route === "forward";
        const [early, late] = fwd ? [p.from, p.to] : [p.to, p.from];
        const c = p.container;
        if (early.parent !== c || late.parent !== c)
            continue; // nested ends may detour around siblings
        const last = infos.get(c).chains.get(`${early.id}→${late.id}`)?.at(-1);
        arrives.set(fwd ? p.end : p.start, last ? contentOrigin(c).y + last.y + last.h / 2 : fwd ? p.start : p.end);
    }
    const range = new Map();
    for (const list of attachments.values()) {
        list.sort((a, b) => a.key - b.key);
        const box = boxOf.get(list[0]);
        const r = R(box);
        const info = infos.get(box);
        // on containers, keep ports clear of the header band
        const headerAcross = info && !down ? info.header : 0;
        const headerAlong = info && down ? info.header : 0;
        const span = a0(list[0].side === "bottom" ? r.w - headerAlong : r.h - headerAcross);
        const start = list[0].side === "bottom" ? r.x + headerAlong : r.y + headerAcross;
        let rooms = list.map((a) => Math.max(a.room, sp.edge));
        let total = rooms.reduce((x, y) => x + y, 0);
        const loops = list.filter((a) => a.loop).reduce((x, a) => x + Math.max(a.room, sp.edge), 0);
        const others = list.filter((a) => !a.loop).length;
        if (total > span && loops > 0 && loops + others * sp.edge <= span) {
            // too short for every label: self loops keep their room (their label sits on them), the other
            // ports share the rest evenly (their labels slide along their edges instead)
            rooms = list.map((a) => (a.loop ? Math.max(a.room, sp.edge) : (span - loops) / others));
            total = span;
        }
        if (list.some((a) => a.room > 0) && total <= span) {
            // ports in slots as wide as their labels, the row of slots centred on the side
            let x = start + (span - total) / 2;
            list.forEach((a, i) => {
                a.at = x + rooms[i] / 2;
                a.slot = rooms[i];
                x += rooms[i];
            });
        }
        else
            list.forEach((a, i) => {
                a.at = start + span * ((i + 1) / (list.length + 1));
                a.slot = span / (list.length + 1);
            });
        range.set(list, { start, span });
    }
    // the last mile: a port where its edge arrives moves to meet it, so the edge runs straight in
    // (between its neighbours, and off a final's rounded ends; a history circle keeps its ports)
    for (const list of attachments.values()) {
        const box = boxOf.get(list[0]);
        if (list[0].side !== "near" || box.kind === "history")
            continue;
        const r = R(box);
        const { start, span } = range.get(list);
        const inset = box.kind === "final" ? (down ? r.w / 2 : r.h / 4) : sp.edge;
        list.forEach((a, i) => {
            const from = arrives.get(a);
            if (from === undefined)
                return;
            const want = typeof from === "number" ? from : from.at;
            const lo = Math.max(start + inset, i > 0 ? list[i - 1].at + sp.edge : Number.NEGATIVE_INFINITY);
            const hi = Math.min(start + span - inset, i + 1 < list.length ? list[i + 1].at - sp.edge : Number.POSITIVE_INFINITY);
            if (lo <= hi)
                a.at = Math.min(hi, Math.max(lo, want));
            // still short: the port it leaves from slides within its slot to meet it
            if (typeof from !== "number" && Math.abs(a.at - want) > 0.5 && boxOf.get(from).kind !== "history") {
                const half = Math.max(0, ((from.slot ?? 0) - sp.edge) / 2);
                from.at = Math.min(from.at + half, Math.max(from.at - half, a.at));
            }
        });
    }
    // ── 3. bend channels per gap (in order of the source port) and lanes per parallel state ──
    const channelUse = new Map();
    const useChannel = (p, key) => (channelUse.get(key) ?? channelUse.set(key, []).get(key)).push(p);
    for (const p of pending) {
        const c = p.container;
        if (p.route === "forward" || p.route === "reversed") {
            const a = layerOf(c, childOf(c, p.from));
            const b = layerOf(c, childOf(c, p.to));
            for (let g = Math.min(a, b); g < Math.max(a, b); g++)
                useChannel(p, `${c.id}|${g}`);
        }
        else if (p.route === "same") {
            const a = layerOf(c, childOf(c, p.from));
            useChannel(p, a < infos.get(c).layers.length - 1 ? `${c.id}|${a}` : `${c.id}|R`);
        }
    }
    // order bends in a gap so parallel runs don't cross: an edge going down bends further out the
    // higher it starts; an edge going up, the lower it starts (canonical: "out" = towards the next layer)
    const ends = (p) => {
        const s0 = p.route === "reversed" ? p.end.at : p.start.at;
        const s1 = p.route === "reversed" ? p.start.at : p.end.at;
        return { s0, s1 };
    };
    for (const [key, list] of channelUse) {
        list.sort((p, q) => {
            const a = ends(p);
            const b = ends(q);
            const downA = a.s1 >= a.s0;
            const downB = b.s1 >= b.s0;
            if (downA !== downB)
                return downA ? -1 : 1;
            return downA ? b.s0 - a.s0 || b.s1 - a.s1 : a.s0 - b.s0 || a.s1 - b.s1;
        });
        list.forEach((p, i) => {
            p.channels.set(key, i);
        });
    }
    const laneUse = new Map();
    for (const p of pending)
        if (p.route === "regions")
            (laneUse.get(p.container) ?? laneUse.set(p.container, []).get(p.container)).push(p);
    for (const list of laneUse.values()) {
        list.sort((p, q) => Math.abs(cx(p.from) - cx(p.to)) - Math.abs(cx(q.from) - cx(q.to)) || p.transition.order - q.transition.order);
        list.forEach((p, i) => {
            p.lane = i;
        });
    }
    const gapStart = (c, g) => {
        const info = infos.get(c);
        return contentOrigin(c).x + info.layerX[g] + info.layerW[g];
    };
    const channelX = (p, c, g) => {
        const info = infos.get(c);
        const last = info.layers.length - 1;
        if (g >= last) {
            const i = p.channels.get(`${c.id}|R`) ?? 0;
            return contentOrigin(c).x + info.layerX[last] + info.layerW[last] + (i + 1) * sp.edge;
        }
        const i = p.channels.get(`${c.id}|${g}`) ?? 0;
        return gapStart(c, g) + info.gapLabel[g] + (i + 1) * sp.edge;
    };
    // hierarchy-aware exits: leave nested boxes on one side without crossing their siblings
    const visibleKids = (P) => (P.kind === "parallel" ? P.children : [...P.children, ...P.history]);
    const escapes = new Map();
    const gutter = (P, y) => {
        const i = escapes.get(P) ?? 0;
        escapes.set(P, i + 1);
        const PR = R(P);
        const top = contentOrigin(P).y - sp.padding / 2;
        const bottom = PR.y + PR.h - sp.padding / 2;
        return { gy: Math.abs(y - top) <= Math.abs(y - bottom) ? top : bottom, off: sp.edge * (0.6 + (i % 3) * 0.4) };
    };
    /** From `start` on a side of `from` (dir +1 = far, −1 = near) out through the same side of its ancestor `upTo`. */
    const exit = (from, upTo, start, dir) => {
        const pts = [start];
        let cur = from;
        let p = start;
        while (cur !== upTo) {
            const P = cur.parent;
            const PR = R(P);
            const cr = R(cur);
            const border = dir > 0 ? PR.x + PR.w : PR.x;
            const blocked = visibleKids(P).some((k) => {
                if (k === cur)
                    return false;
                const r = R(k);
                const beyond = dir > 0 ? r.x >= cr.x + cr.w - 0.5 : r.x + r.w <= cr.x + 0.5;
                return beyond && r.y - 2 < p.y && p.y < r.y + r.h + 2;
            });
            if (blocked) {
                const { gy, off } = gutter(P, p.y);
                const xe = dir > 0 ? cr.x + cr.w + off : cr.x - off;
                pts.push({ x: xe, y: p.y }, { x: xe, y: gy });
                p = { x: border, y: gy };
            }
            else
                p = { x: border, y: p.y };
            pts.push(p);
            cur = P;
        }
        return pts;
    };
    /** Through `upTo`'s side into `end` on the same side of `to` (the reverse of an exit). */
    const enter = (to, upTo, end, dir) => exit(to, upTo, end, dir).reverse();
    /** Horizontal run through layers lo…hi (canonical), bending in each gap's channel and passing dummies. */
    const corridor = (p, c, lo, hi, yStart, yEnd) => {
        const info = infos.get(c);
        const A = childOf(c, p.route === "reversed" ? p.to : p.from);
        const B = childOf(c, p.route === "reversed" ? p.from : p.to);
        const chain = info.chains.get(`${A.id}→${B.id}`) ?? [];
        const pts = [];
        let y = yStart;
        for (let g = lo; g < hi; g++) {
            const x = channelX(p, c, g);
            pts.push({ x, y });
            const next = g + 1 < hi ? chain[g - lo] : undefined;
            y = next ? contentOrigin(c).y + next.y + next.h / 2 : yEnd;
            pts.push({ x, y });
            if (next)
                pts.push({ x: contentOrigin(c).x + info.layerX[g + 1] + info.layerW[g + 1], y });
        }
        return pts;
    };
    const laneY = (c, lane) => {
        const r = R(c);
        return r.y + r.h - sp.padding / 2 - (infos.get(c).lanes - lane) * sp.edge;
    };
    const routed = [];
    for (const p of pending) {
        const S = R(p.from);
        const T = R(p.to);
        let pts = [];
        let prefer = 0; // index of the segment the label would like to sit on
        const c = p.container;
        switch (p.route) {
            case "forward": {
                const A = childOf(c, p.from);
                const B = childOf(c, p.to);
                const out = exit(p.from, A, { x: S.x + S.w, y: p.start.at }, 1);
                const inn = enter(p.to, B, { x: T.x, y: p.end.at }, -1);
                pts = [...out, ...corridor(p, c, layerOf(c, A), layerOf(c, B), out[out.length - 1].y, inn[0].y), ...inn];
                prefer = 0; // at the source: a label further along reads as belonging to something else
                break;
            }
            case "reversed": {
                // laid out like a forward edge from the target to the source, then reversed
                const A = childOf(c, p.from);
                const B = childOf(c, p.to);
                const out = exit(p.to, B, { x: T.x + T.w, y: p.end.at }, 1);
                const inn = enter(p.from, A, { x: S.x, y: p.start.at }, -1);
                pts = [...out, ...corridor(p, c, layerOf(c, B), layerOf(c, A), out[out.length - 1].y, inn[0].y), ...inn].reverse();
                prefer = 0; // (reversed) at the source too
                break;
            }
            case "same": {
                const A = childOf(c, p.from);
                const B = childOf(c, p.to);
                const out = exit(p.from, A, { x: S.x + S.w, y: p.start.at }, 1);
                const inn = enter(p.to, B, { x: T.x + T.w, y: p.end.at }, 1);
                const x = channelX(p, c, layerOf(c, A));
                pts = [...out, { x, y: out[out.length - 1].y }, { x, y: inn[0].y }, ...inn];
                prefer = 0;
                break;
            }
            case "regions": {
                const x0 = p.start.at;
                const x1 = p.end.at;
                const ly = laneY(c, p.lane);
                pts = [
                    { x: x0, y: S.y + S.h },
                    { x: x0, y: ly },
                    { x: x1, y: ly },
                    { x: x1, y: T.y + T.h },
                ];
                prefer = 1;
                break;
            }
            case "to-ancestor": {
                const out = exit(p.from, childOf(p.to, p.from), { x: S.x + S.w, y: p.start.at }, 1);
                const last = out[out.length - 1];
                pts = [...out, { x: T.x + T.w - 2, y: last.y }];
                prefer = 0;
                break;
            }
            case "to-descendant": {
                // from just inside the container, along its top gutter, then down just before the target
                const B = childOf(p.from, p.to);
                const inn = enter(p.to, B, { x: T.x, y: p.end.at }, -1);
                const first = inn[0];
                const gy = contentOrigin(p.from).y - sp.padding / 2;
                const fi = infos.get(p.from);
                const xg = fi.kind === "parallel" ? first.x - sp.edge : contentOrigin(p.from).x + fi.layerX[layerOf(p.from, B)] - sp.edge;
                pts = [{ x: S.x + sp.padding / 3, y: gy }, { x: xg, y: gy }, { x: xg, y: first.y }, ...inn];
                prefer = 0;
                break;
            }
            case "self": {
                const out = sp.edge * SELF_OUT;
                // the loop's ends, as far apart as its label needs, within its slot
                const half = Math.max(sp.edge / 2, Math.min(labelCanon(p.transition).h + sp.label, p.start.slot - sp.edge) / 2);
                const yA = p.start.at - half;
                const yB = p.start.at + half;
                pts = [
                    { x: S.x + S.w, y: yA },
                    { x: S.x + S.w + out, y: yA },
                    { x: S.x + S.w + out, y: yB },
                    { x: S.x + S.w, y: yB },
                ];
                prefer = 1;
                break;
            }
        }
        const kind = p.route === "forward" ? "forward" : p.route === "self" || p.route === "to-ancestor" || p.route === "to-descendant" ? p.route : "back";
        const simple = simplify(pts);
        // map the preferred segment through simplification: nearest segment to the original midpoint
        const a = pts[Math.min(prefer, pts.length - 2)];
        const b = pts[Math.min(prefer + 1, pts.length - 1)];
        const mid = { x: (a.x + b.x) / 2, y: (a.y + b.y) / 2 };
        let best = 0;
        let bestD = Number.POSITIVE_INFINITY;
        for (let i = 0; i + 1 < simple.length; i++) {
            const d = distToSegment(mid, simple[i], simple[i + 1]);
            if (d < bestD) {
                bestD = d;
                best = i;
            }
        }
        const edge = {
            transition: p.transition,
            target: p.target,
            from: p.from,
            to: p.to,
            kind,
            points: simple.map((q) => tp(q, down)),
        };
        routed.push({ edge, points: simple, prefer: best });
    }
    // ── 5. labels (canonical): on their own route — the preferred segment first, then the others,
    //       sliding along each; only then stepping aside ──
    const obstacles = [];
    for (const [s, r] of abs) {
        const info = infos.get(s);
        if (s === ctx.root)
            continue;
        if (!info)
            obstacles.push(tr(r, down));
        else if (info.header > 0)
            obstacles.push(tr({ x: r.x, y: r.y, w: r.w, h: info.header }, down));
    }
    const placed = [];
    const free = (r) => !placed.some((o) => overlaps(o, r)) && !obstacles.some((o) => overlaps(o, r));
    const labelled = new Set(); // a transition with several targets is labelled once
    // self loops first: their label has one place (on the loop); the others can slide along their edges
    const labelOrder = [...routed.filter((r) => r.edge.kind === "self"), ...routed.filter((r) => r.edge.kind !== "self")];
    for (const { edge, points, prefer } of labelOrder) {
        const real = ctx.opts.labelSize(edge.transition);
        if (!(real.w > 0 && real.h > 0) || labelled.has(edge.transition))
            continue;
        labelled.add(edge.transition);
        const size = labelCanon(edge.transition);
        const segs = points.slice(1).map((b, i) => [points[i], b]);
        // the preferred segment, then the ones next to it along the route (a label far from its source
        // reads as belonging to something else), longer ones first among equals
        const order = [
            prefer,
            ...segs
                .map((_, i) => i)
                .filter((i) => i !== prefer)
                .sort((i, j) => Math.abs(i - prefer) - Math.abs(j - prefer) || segLen(segs[j]) - segLen(segs[i])),
        ];
        let chosen;
        const rectAt = (x, y) => ({ x: x - size.w / 2, y: y - size.h / 2, w: size.w, h: size.h });
        for (const i of order) {
            const [a, b] = segs[i];
            const horizontal = Math.abs(a.y - b.y) < 0.01;
            const room = horizontal ? Math.abs(b.x - a.x) - size.w : Math.abs(b.y - a.y) - size.h;
            if (room < 4)
                continue;
            // an edge between layers that runs straight from its port: the label just past the port first
            const len = segLen(segs[i]);
            const nearPort = i === 0 && horizontal && (edge.kind === "forward" || edge.kind === "back") ? [(size.w / 2 + 2 * sp.label) / len] : [];
            for (const t of [...nearPort, 0.5, 0.3, 0.7, 0.15, 0.85]) {
                const r = rectAt(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t);
                // keep the label inside the segment's extent
                if (horizontal
                    ? r.x < Math.min(a.x, b.x) || r.x + r.w > Math.max(a.x, b.x)
                    : r.y < Math.min(a.y, b.y) || r.y + r.h > Math.max(a.y, b.y))
                    continue;
                if (free(inflate(r, 2))) {
                    chosen = r;
                    break;
                }
            }
            if (chosen)
                break;
        }
        // beside a segment, just clear of the line: either side, preferred segment first
        for (const i of chosen ? [] : order) {
            const [a, b] = segs[i];
            const horizontal = Math.abs(a.y - b.y) < 0.01;
            const room = horizontal ? Math.abs(b.x - a.x) - size.w : Math.abs(b.y - a.y) - size.h;
            if (room < 0)
                continue;
            const off = (horizontal ? size.h : size.w) / 2 + 4;
            for (const t of [0.5, 0.3, 0.7]) {
                const mx = a.x + (b.x - a.x) * t;
                const my = a.y + (b.y - a.y) * t;
                for (const side of [1, -1]) {
                    const r = horizontal ? rectAt(mx, my + side * off) : rectAt(mx + side * off, my);
                    if (free(inflate(r, 2))) {
                        chosen = r;
                        break;
                    }
                }
                if (chosen)
                    break;
            }
            if (chosen)
                break;
        }
        if (!chosen) {
            // step aside from a segment, closest first: the preferred one, then the others
            const mid = (i) => {
                const [a, b] = segs[i];
                return { horizontal: Math.abs(a.y - b.y) < 0.01, mx: (a.x + b.x) / 2, my: (a.y + b.y) / 2 };
            };
            for (const i of order) {
                const { horizontal, mx, my } = mid(i);
                const step = (horizontal ? size.h : size.w) + 4;
                for (const k of [1, -1, 2, -2, 3, -3, 4, -4, 5, -5]) {
                    const r = horizontal ? rectAt(mx, my + k * step * 0.6) : rectAt(mx + k * step * 0.6, my);
                    if (free(inflate(r, 2))) {
                        chosen = r;
                        break;
                    }
                }
                if (chosen)
                    break;
            }
            const { mx, my } = mid(prefer);
            chosen ??= rectAt(mx, my);
        }
        placed.push(chosen);
        edge.label = tr(chosen, down);
    }
    // ── 6. initial markers: a dot just before each (drawn) initial target ──
    const initials = [];
    for (const [c, info] of infos) {
        if (info.kind === "parallel" || !c.initial)
            continue;
        for (const target of c.initial.targets) {
            const to = drawn(target);
            if (!within(to, c) || to === c)
                continue;
            const T = R(to);
            const ty = T.y + Math.min(T.h / 2, 16);
            const dot = { x: T.x - sp.edge * 1.6 - INITIAL_DOT / 2, y: ty };
            initials.push({
                container: c,
                at: tp(dot, down),
                points: [
                    { x: dot.x + INITIAL_DOT / 2, y: ty },
                    { x: T.x, y: ty },
                ].map((q) => tp(q, down)),
                target: to,
            });
        }
    }
    return { edges: routed.map((r) => r.edge), initials, inside };
}
const a0 = (n) => Math.max(0, n);
const segLen = ([a, b]) => Math.abs(b.x - a.x) + Math.abs(b.y - a.y);
function distToSegment(p, a, b) {
    const dx = b.x - a.x;
    const dy = b.y - a.y;
    const len = dx * dx + dy * dy;
    const t = len ? Math.max(0, Math.min(1, ((p.x - a.x) * dx + (p.y - a.y) * dy) / len)) : 0;
    return Math.hypot(p.x - (a.x + t * dx), p.y - (a.y + t * dy));
}
const overlaps = (a, b) => a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
const inflate = (r, d) => ({ x: r.x - d, y: r.y - d, w: r.w + 2 * d, h: r.h + 2 * d });
/** Straighten sub-pixel jogs, then drop repeated points and the middle of collinear runs. */
function simplify(input) {
    const points = input.map((p) => ({ ...p }));
    // a jog of less than a pixel (ports that differ by rounding) only splits a straight line in two:
    // move the run of points sharing the jogged coordinate onto the previous point's
    for (let i = 1; i < points.length; i++)
        for (const axis of ["x", "y"]) {
            const d = Math.abs(points[i][axis] - points[i - 1][axis]);
            if (!(d > 0.01 && d < 1))
                continue;
            const old = points[i][axis];
            for (let j = i; j < points.length && Math.abs(points[j][axis] - old) < 0.01; j++)
                points[j][axis] = points[i - 1][axis];
        }
    const out = [];
    for (const p of points) {
        const last = out[out.length - 1];
        if (last && Math.abs(last.x - p.x) < 0.01 && Math.abs(last.y - p.y) < 0.01)
            continue;
        out.push(p);
        while (out.length >= 3) {
            const [a, b, c] = out.slice(-3);
            const collinear = (Math.abs(a.x - b.x) < 0.01 && Math.abs(b.x - c.x) < 0.01) || (Math.abs(a.y - b.y) < 0.01 && Math.abs(b.y - c.y) < 0.01);
            if (!collinear)
                break;
            out.splice(out.length - 2, 1);
        }
    }
    return out;
}
/**
 * Greedy feedback arc set ordering (Eades, Lin & Smyth 1993), weighted: returns
 * each node's position in an order that keeps most edge weight pointing
 * forward. When no node is a source or a sink, a `preferred` node (the initial
 * child) goes first whatever its weights, so a cycle through the initial state
 * is drawn from it: a retry loop's heavier way back (paying → cart) must not
 * put `paying` before the `cart` the chart starts in. Deterministic: then the
 * most (out − in) weight, then input order.
 */
function feedbackArcOrder(nodes, edges, preferred) {
    const left = [];
    const right = [];
    const remaining = new Set(nodes);
    const inW = (n) => edges.reduce((s, e) => s + (e.to === n && e.from !== n && remaining.has(e.from) ? e.weight : 0), 0);
    const outW = (n) => edges.reduce((s, e) => s + (e.from === n && e.to !== n && remaining.has(e.to) ? e.weight : 0), 0);
    const pick = (pred) => {
        const cands = nodes.filter((n) => remaining.has(n) && pred(n));
        return cands.find((n) => preferred.has(n)) ?? cands[0];
    };
    while (remaining.size) {
        let changed = true;
        while (changed) {
            changed = false;
            // sinks (nothing going out) go to the end — but never the preferred start while it has alternatives
            const sink = nodes.filter((n) => remaining.has(n) && outW(n) === 0 && !(preferred.has(n) && remaining.size > 1)).pop();
            if (sink !== undefined) {
                remaining.delete(sink);
                right.unshift(sink);
                changed = true;
                continue;
            }
            const source = pick((n) => inW(n) === 0);
            if (source !== undefined) {
                remaining.delete(source);
                left.push(source);
                changed = true;
            }
        }
        if (!remaining.size)
            break;
        const start = nodes.find((n) => remaining.has(n) && preferred.has(n));
        if (start !== undefined) {
            remaining.delete(start);
            left.push(start);
            continue;
        }
        let best;
        let bestDelta = Number.NEGATIVE_INFINITY;
        for (const n of nodes) {
            if (!remaining.has(n))
                continue;
            const delta = outW(n) - inW(n);
            if (delta > bestDelta) {
                bestDelta = delta;
                best = n;
            }
        }
        remaining.delete(best);
        left.push(best);
    }
    return new Map([...left, ...right].map((n, i) => [n, i]));
}
/** How many container borders a transition crosses from `from` to `to` (their boxes, as drawn). */
function borders(from, to) {
    let lca = from.parent;
    while (lca && !within(to, lca))
        lca = lca.parent;
    if (!lca)
        return 0;
    return from.depth - lca.depth - 1 + (to.depth - lca.depth - 1);
}
/** A transition crossing at least this many container borders is listed, not routed. */
export const PORTAL_BORDERS = 3;
/**
 * Transitions better listed in their source's box ("event → target") than drawn as edges:
 * a container's transitions into its own descendants ("from anywhere in here"), and
 * transitions that cross `PORTAL_BORDERS` or more container borders on their way. Both
 * would otherwise run long lines across the chart. Pass the result to `layoutChart` as
 * `portals`. Deterministic; depends on which containers are `collapsed`.
 */
export function portalTransitions(root, collapsed = new Set()) {
    const drawn = (s) => {
        let top = s;
        for (let n = s.parent; n; n = n.parent)
            if (collapsed.has(n))
                top = n;
        return top;
    };
    const out = new Set();
    const walk = (s) => {
        for (const t of s.transitions) {
            if (!t.targets.length)
                continue;
            const from = drawn(t.source);
            const far = t.targets.every((target) => {
                const to = drawn(target);
                if (to === from)
                    return false;
                if (within(to, from))
                    return true; // from anywhere inside `from`
                if (within(from, to))
                    return false; // out to an ancestor: a short hop through its border
                return borders(from, to) >= PORTAL_BORDERS;
            });
            if (far)
                out.add(t);
        }
        for (const k of [...s.children, ...s.history])
            walk(k);
    };
    walk(root);
    return out;
}
/**
 * Which containers to fold so that at most `maxBoxes` boxes are drawn: the
 * largest containers first (each folds into one box), never the root, and
 * never a container that holds one of the `keep` states (e.g. the active ones)
 * while there is anything else to fold. Deterministic.
 */
export function autoCollapse(root, maxBoxes, keep = new Set()) {
    const size = new Map();
    const count = (s) => {
        let n = 0;
        for (const k of [...s.children, ...s.history])
            n += 1 + count(k);
        size.set(s, n);
        return n;
    };
    let visible = count(root);
    const collapsed = new Set();
    const holdsKept = (s) => [...keep].some((k) => k !== s && within(k, s));
    const candidates = () => {
        const out = [];
        const walk = (s) => {
            for (const k of s.children) {
                if (!(k.children.length || k.history.length))
                    continue;
                out.push(k);
                walk(k);
            }
        };
        walk(root);
        return out.filter((c) => ![...collapsed].some((x) => within(c, x)));
    };
    while (visible > maxBoxes) {
        const list = candidates();
        if (!list.length)
            break;
        // prefer containers without kept states; among those the largest (then document order)
        list.sort((a, b) => Number(holdsKept(a)) - Number(holdsKept(b)) || size.get(b) - size.get(a) || a.order - b.order);
        const c = list[0];
        // folding c hides its descendants, minus the ones already hidden by folded containers inside it
        let hidden = size.get(c);
        for (const x of collapsed)
            if (within(x, c)) {
                hidden -= size.get(x);
                collapsed.delete(x);
            }
        collapsed.add(c);
        visible -= hidden;
    }
    return collapsed;
}
//# sourceMappingURL=layout.js.map