// The optional SCXML embedder owns this XML vocabulary. Each session gets its
// own node identities. The wire representation carries source, preorder rows
// and node offsets, so receiving realms can reconstruct the same tree.
export function createDom() {
    const nodes = new WeakMap();
    function select(name: any) {
        const node = nodes.get(this);
        const result = [];
        const tag = String(name);
        for (let i = node.index + 1; i < node.end; i++) {
            const element = node.tree.views[i];
            if (tag === '*' || element.tagName === tag) result.push(element);
        }
        return result;
    }
    function attribute(name: any) {
        const row = nodes.get(this);
        const attrs = row.tree.wire[1][row.index - 1][4];
        const key = String(name);
        return Object.hasOwn(attrs, key) ? attrs[key] : null;
    }
    const documentProto = {getElementsByTagName: select};
    const elementProto = {getElementsByTagName: select, getAttribute: attribute};
    function hydrate(wire: any) {
        const rows = wire[1];
        const doc = Object.create(documentProto);
        const tree = {wire, views: [doc]};
        const documentInfo = {tree, index: 0, end: rows.length + 1};
        nodes.set(doc, documentInfo);
        const parents = [documentInfo];
        for (let i = 0; i < rows.length; i++) {
            const row = rows[i];
            const depth = row[0];
            while (parents.length > depth + 1) parents.pop().end = i + 1;
            const element = Object.create(elementProto);
            element.localName = row[2];
            element.namespaceURI = row[3] || null;
            element.prefix = row[1] || null;
            element.tagName = row[1] ? row[1] + ':' + row[2] : row[2];
            const info = {tree, index: i + 1, end: rows.length + 1};
            parents.push(info);
            tree.views.push(element);
            nodes.set(element, info);
        }
        doc.documentElement = tree.views[1];
        return tree;
    }
    // Keep a side table of actual node paths, so ordinary XML-looking strings
    // and records survive transport. Repeated nodes share identity on receipt.
    function pack(value: any) {
        const paths = [], docs = [], seenDocs = new Map(), active = new Set();
        function visit(v: any, path: any) {
            if (v === null || typeof v !== 'object') return v;
            const node = nodes.get(v);
            if (node !== undefined) {
                const tree = node.tree;
                if (!seenDocs.has(tree)) {
                    seenDocs.set(tree, docs.length);
                    docs.push(tree.wire);
                }
                paths.push([path.concat([]), seenDocs.get(tree), node.index]);
                return tree.wire[0];
            }
            if (active.has(v)) throw new TypeError('Cyclic SCXML event data');
            active.add(v);
            const array = Array.isArray(v);
            const start = paths.length;
            const out = array ? [] : Object.create(null);
            const keys = array ? [] : Object.keys(v);
            const length = array ? v.length : keys.length;
            for (let i = 0; i < length; i++) {
                const key = array ? i : keys[i];
                path.push(key);
                out[key] = visit(v[key], path);
                path.pop();
            }
            active.delete(v);
            if (paths.length === start) return v;
            if (!array && Object.getOwnPropertySymbols(v).length)
                throw new TypeError('Symbol keys cannot travel in SCXML event data');
            return out;
        }
        const data = visit(value, []);
        return [data, paths.length ? [docs, paths] : []];
    }
    function unpack(value: any, extra: any) {
        const docs = extra[0], paths = extra[1];
        for (let i = 0; i < docs.length; i++) docs[i] = hydrate(docs[i]);
        for (let i = 0; i < paths.length; i++) {
            const entry = paths[i], path = entry[0];
            const node = docs[entry[1]].views[entry[2]];
            if (!path.length) value = node;
            else {
                let parent = value;
                for (let j = 0; j + 1 < path.length; j++) parent = parent[path[j]];
                parent[path[path.length - 1]] = node;
            }
        }
        return value;
    }
    function stringValue(v: any) {
        const node = nodes.get(v);
        return node !== undefined && node.index === 0 ? node.tree.wire[0] : String(v);
    }
    return {hydrate, pack, unpack, stringValue};
}
export function readDocument(dom: any, wire: any) { return dom.hydrate(wire).views[0]; }
export function documentText(dom: any, value: any) { return dom.stringValue(value); }
export function packDocuments(dom: any, value: any) { return dom.pack(value); }
export function unpackDocuments(dom: any, value: any, metadata: any) { return dom.unpack(value, metadata); }
export function firstPart(pair: any) { return pair[0]; }
export function secondPart(pair: any) { return pair[1]; }
