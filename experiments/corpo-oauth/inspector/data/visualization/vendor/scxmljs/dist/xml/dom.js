/**
 * A small, namespace-aware XML DOM: what `parseSCXML` returns when the
 * environment has no `DOMParser` of its own (Node, Bun, Deno).
 *
 * It implements the part of the DOM Standard the library and chart code use,
 * with the Standard's semantics. Audited uses on parsed SCXML documents
 * (packages/scxmljs/src, 2026-11-25):
 *
 * - session.ts: `getElementsByTagName("parsererror")`, `documentElement`,
 *   `textContent`, `getAttribute`, `namespaceURI`, `localName`, `children`,
 *   `nodeType`, `cloneNode(deep)`, `appendChild`;
 * - model.ts, diagnostics.ts: `children`, `namespaceURI`, `localName`,
 *   `getAttribute`, `hasAttribute`, `textContent`, `getElementsByTagNameNS`;
 * - element-events.ts (`reflect`, `elementEvents`): `setAttribute`,
 *   `removeAttribute`, `ownerDocument` (its `defaultView`), `dispatchEvent`;
 * - datamodel-base.ts / datamodel-trusted.ts: `nodeType`, `nodeName`,
 *   `cloneNode(true)` (XML values are handed to trusted chart code as they
 *   are, so chart code may use any of the API below);
 * - datamodel-quickjs.ts: `nodeType`, `documentElement`, `nodeValue`,
 *   `localName`, `prefix`, `namespaceURI`, `attributes` (iterable, `name`,
 *   `value`), `childNodes`;
 * - view/describe.ts: `previousSibling`, `nodeType`, `nodeValue` (comments
 *   before a state).
 *
 * Besides those: the tree accessors (`parentNode`, `parentElement`,
 * `firstChild`, `lastChild`, `nextSibling`, `firstElementChild`, …),
 * `insertBefore` / `removeChild` / `replaceChild` / `remove`, the attribute
 * methods with and without namespaces, `lookupNamespaceURI`, `isEqualNode`,
 * `contains`, `normalize`, the `create*` factories of `Document`, and
 * `XMLSerializer`.
 *
 * Left out on purpose: selectors (`querySelector`, `closest`, `matches`),
 * live collections (`children` and `getElementsByTagName*` return fresh
 * arrays), `DocumentType` and `DocumentFragment` nodes, mutation observers,
 * ranges, `baseURI`, and event propagation: nodes are `EventTarget`s where
 * the runtime has one, but an event dispatched on a node does not bubble to
 * its ancestors.
 */
export const XML_NS = "http://www.w3.org/XML/1998/namespace";
export const XMLNS_NS = "http://www.w3.org/2000/xmlns/";
/** `EventTarget` where the runtime has one (every current one does). */
const Base = typeof EventTarget === "function" ? EventTarget : class {
};
function domError(message, name) {
    return typeof DOMException === "function" ? new DOMException(message, name) : new Error(`${name}: ${message}`);
}
/** An array with the `item()` of `NodeList` / `HTMLCollection`. */
export class NodeArray extends Array {
    item(index) {
        return this[index] ?? null;
    }
}
function nodeArray(items) {
    const out = new NodeArray();
    for (const i of items)
        out.push(i);
    return out;
}
export class Node extends Base {
    static ELEMENT_NODE = 1;
    static ATTRIBUTE_NODE = 2;
    static TEXT_NODE = 3;
    static CDATA_SECTION_NODE = 4;
    static PROCESSING_INSTRUCTION_NODE = 7;
    static COMMENT_NODE = 8;
    static DOCUMENT_NODE = 9;
    /** The node's parent, or null. */
    parentNode = null;
    /** The children (live: the array the node keeps; change it through the methods). */
    childNodes = new NodeArray();
    ownerDocument;
    constructor(ownerDocument) {
        super();
        this.ownerDocument = ownerDocument;
    }
    get parentElement() {
        return this.parentNode instanceof Element ? this.parentNode : null;
    }
    get firstChild() {
        return this.childNodes[0] ?? null;
    }
    get lastChild() {
        return this.childNodes[this.childNodes.length - 1] ?? null;
    }
    get previousSibling() {
        const siblings = this.parentNode?.childNodes;
        return siblings?.[siblings.indexOf(this) - 1] ?? null;
    }
    get nextSibling() {
        const siblings = this.parentNode?.childNodes;
        if (!siblings)
            return null;
        return siblings[siblings.indexOf(this) + 1] ?? null;
    }
    get nodeValue() {
        return null;
    }
    set nodeValue(_v) { }
    get textContent() {
        return null;
    }
    set textContent(_v) { }
    hasChildNodes() {
        return this.childNodes.length > 0;
    }
    /** Whether `other` is this node or one of its descendants. */
    contains(other) {
        for (let n = other; n; n = n.parentNode)
            if (n === this)
                return true;
        return false;
    }
    appendChild(node) {
        return this.insertBefore(node, null);
    }
    insertBefore(node, ref) {
        if (!(this instanceof Element || this instanceof Document))
            throw domError("This node can't have children", "HierarchyRequestError");
        if (node.contains(this))
            throw domError("The new child contains the parent", "HierarchyRequestError");
        if (ref && ref.parentNode !== this)
            throw domError("The reference node is not a child of this node", "NotFoundError");
        if (this instanceof Document && !(node instanceof Comment || node instanceof ProcessingInstruction)) {
            if (!(node instanceof Element) || (this.documentElement && this.documentElement !== node))
                throw domError("A document has one element child and no text", "HierarchyRequestError");
        }
        if (ref === node)
            ref = node.nextSibling;
        node.parentNode?.removeChild(node);
        adopt(node, this.ownerDocument ?? this);
        node.parentNode = this;
        const at = ref ? this.childNodes.indexOf(ref) : this.childNodes.length;
        this.childNodes.splice(at, 0, node);
        return node;
    }
    removeChild(node) {
        const at = this.childNodes.indexOf(node);
        if (at < 0)
            throw domError("The node is not a child of this node", "NotFoundError");
        this.childNodes.splice(at, 1);
        node.parentNode = null;
        return node;
    }
    replaceChild(node, old) {
        if (old.parentNode !== this)
            throw domError("The node to replace is not a child of this node", "NotFoundError");
        if (node !== old) {
            this.insertBefore(node, old);
            this.removeChild(old);
        }
        return old;
    }
    /** Merges adjacent Text nodes (not CDATA sections) and drops empty ones, in the whole subtree. */
    normalize() {
        for (let i = 0; i < this.childNodes.length; i++) {
            const c = this.childNodes[i];
            if (c.nodeType !== 3) {
                c.normalize();
                continue;
            }
            const t = c;
            let next = t.nextSibling;
            while (next && next.nodeType === 3) {
                t.data += next.data;
                this.removeChild(next);
                next = t.nextSibling;
            }
            if (!t.data) {
                this.removeChild(t);
                i--;
            }
        }
    }
    /** DOM Standard "locate a namespace". */
    lookupNamespaceURI(prefix) {
        const p = prefix || null;
        if (this instanceof Document)
            return this.documentElement?.lookupNamespaceURI(p) ?? null;
        let el = this instanceof Element ? this : this.parentElement;
        if (p === "xml")
            return XML_NS;
        if (p === "xmlns")
            return XMLNS_NS;
        for (; el; el = el.parentElement) {
            if (el.namespaceURI !== null && el.prefix === p)
                return el.namespaceURI;
            const decl = p === null ? el.getAttributeNodeNS(XMLNS_NS, "xmlns") : el.getAttributeNodeNS(XMLNS_NS, p);
            if (decl && (p === null ? decl.prefix === null : decl.prefix === "xmlns"))
                return decl.value || null;
        }
        return null;
    }
    /** DOM Standard "node equals". */
    isEqualNode(other) {
        if (!other || other.nodeType !== this.nodeType || other.nodeName !== this.nodeName)
            return false;
        if (this instanceof Element) {
            const o = other;
            if (this.namespaceURI !== o.namespaceURI || this.prefix !== o.prefix || this.localName !== o.localName)
                return false;
            if (this.attributes.length !== o.attributes.length)
                return false;
            for (const a of this.attributes)
                if (o.getAttributeNS(a.namespaceURI, a.localName) !== a.value)
                    return false;
        }
        else if (this instanceof CharacterData) {
            if (this.data !== other.data)
                return false;
            if (this instanceof ProcessingInstruction && this.target !== other.target)
                return false;
        }
        if (this.childNodes.length !== other.childNodes.length)
            return false;
        return this.childNodes.every((c, i) => c.isEqualNode(other.childNodes[i]));
    }
    isSameNode(other) {
        return this === other;
    }
}
function adopt(node, doc) {
    if (node.ownerDocument === doc)
        return;
    node.ownerDocument = doc;
    if (node instanceof Element)
        for (const a of node.attributes)
            a.ownerDocument = doc;
    for (const c of node.childNodes)
        adopt(c, doc);
}
/** An attribute. Not a tree node: it lives in its element's `attributes`. */
export class Attr {
    nodeType = 2;
    namespaceURI;
    prefix;
    localName;
    value;
    ownerElement = null;
    ownerDocument;
    specified = true;
    constructor(doc, ns, prefix, localName, value) {
        this.ownerDocument = doc;
        this.namespaceURI = ns;
        this.prefix = prefix;
        this.localName = localName;
        this.value = value;
    }
    get name() {
        return this.prefix ? `${this.prefix}:${this.localName}` : this.localName;
    }
    get nodeName() {
        return this.name;
    }
    get nodeValue() {
        return this.value;
    }
    set nodeValue(v) {
        this.value = String(v);
    }
    get textContent() {
        return this.value;
    }
    set textContent(v) {
        this.value = String(v);
    }
}
/** `Element.attributes`: an array of `Attr` with `NamedNodeMap`'s lookups. */
export class NamedNodeMap extends NodeArray {
    getNamedItem(name) {
        return this.find((a) => a.name === name) ?? null;
    }
    getNamedItemNS(ns, localName) {
        const n = ns || null;
        return this.find((a) => a.namespaceURI === n && a.localName === localName) ?? null;
    }
}
function splitName(qualifiedName) {
    const i = qualifiedName.indexOf(":");
    return i < 0 ? [null, qualifiedName] : [qualifiedName.slice(0, i), qualifiedName.slice(i + 1)];
}
function descendants(root, out, test) {
    for (const c of root.childNodes)
        if (c instanceof Element) {
            if (test(c))
                out.push(c);
            descendants(c, out, test);
        }
    return out;
}
function byTagName(root, qualifiedName) {
    return descendants(root, new NodeArray(), (e) => qualifiedName === "*" || e.tagName === qualifiedName);
}
function byTagNameNS(root, ns, localName) {
    const n = ns || null;
    return descendants(root, new NodeArray(), (e) => (ns === "*" || e.namespaceURI === n) && (localName === "*" || e.localName === localName));
}
function textOf(node) {
    let s = "";
    for (const c of node.childNodes)
        if (c instanceof Element)
            s += textOf(c);
        else if (c.nodeType === 3 || c.nodeType === 4)
            s += c.data;
    return s;
}
export class Element extends Node {
    nodeType = 1;
    namespaceURI;
    prefix;
    localName;
    attributes = new NamedNodeMap();
    constructor(doc, ns, prefix, localName) {
        super(doc);
        this.namespaceURI = ns;
        this.prefix = prefix;
        this.localName = localName;
    }
    get tagName() {
        return this.prefix ? `${this.prefix}:${this.localName}` : this.localName;
    }
    get nodeName() {
        return this.tagName;
    }
    get textContent() {
        return textOf(this);
    }
    set textContent(v) {
        for (const c of [...this.childNodes])
            this.removeChild(c);
        if (v != null && v !== "")
            this.appendChild(new Text(this.ownerDocument, String(v)));
    }
    get children() {
        return nodeArray(this.childNodes.filter((c) => c instanceof Element));
    }
    get childElementCount() {
        return this.children.length;
    }
    get firstElementChild() {
        return this.childNodes.find((c) => c instanceof Element) ?? null;
    }
    get lastElementChild() {
        return this.children.at(-1) ?? null;
    }
    get nextElementSibling() {
        for (let n = this.nextSibling; n; n = n.nextSibling)
            if (n instanceof Element)
                return n;
        return null;
    }
    get previousElementSibling() {
        for (let n = this.previousSibling; n; n = n.previousSibling)
            if (n instanceof Element)
                return n;
        return null;
    }
    hasAttributes() {
        return this.attributes.length > 0;
    }
    getAttributeNames() {
        return this.attributes.map((a) => a.name);
    }
    getAttributeNode(name) {
        return this.attributes.getNamedItem(name);
    }
    getAttributeNodeNS(ns, localName) {
        return this.attributes.getNamedItemNS(ns, localName);
    }
    getAttribute(name) {
        return this.getAttributeNode(name)?.value ?? null;
    }
    getAttributeNS(ns, localName) {
        return this.getAttributeNodeNS(ns, localName)?.value ?? null;
    }
    hasAttribute(name) {
        return this.getAttributeNode(name) !== null;
    }
    hasAttributeNS(ns, localName) {
        return this.getAttributeNodeNS(ns, localName) !== null;
    }
    /** Sets the first attribute named `name`, or adds one in no namespace. */
    setAttribute(name, value) {
        const a = this.getAttributeNode(name);
        if (a)
            a.value = String(value);
        else
            this.#add(new Attr(this.ownerDocument, null, null, name, String(value)));
    }
    setAttributeNS(ns, qualifiedName, value) {
        const [prefix, localName] = splitName(qualifiedName);
        const n = ns || null;
        if ((prefix !== null && n === null) || (prefix === "xml" && n !== XML_NS))
            throw domError(`Invalid namespace for ${qualifiedName}`, "NamespaceError");
        if ((qualifiedName === "xmlns" || prefix === "xmlns") !== (n === XMLNS_NS))
            throw domError(`Invalid namespace for ${qualifiedName}`, "NamespaceError");
        const a = this.getAttributeNodeNS(n, localName);
        if (a)
            a.value = String(value);
        else
            this.#add(new Attr(this.ownerDocument, n, prefix, localName, String(value)));
    }
    removeAttribute(name) {
        const a = this.getAttributeNode(name);
        if (a)
            this.#remove(a);
    }
    removeAttributeNS(ns, localName) {
        const a = this.getAttributeNodeNS(ns, localName);
        if (a)
            this.#remove(a);
    }
    /** Adds a parsed attribute (the parser has checked it is not a duplicate). */
    #add(a) {
        a.ownerElement = this;
        this.attributes.push(a);
    }
    #remove(a) {
        this.attributes.splice(this.attributes.indexOf(a), 1);
        a.ownerElement = null;
    }
    /** @internal for the parser and cloneNode */
    addAttribute(a) {
        this.#add(a);
    }
    getElementsByTagName(qualifiedName) {
        return byTagName(this, qualifiedName);
    }
    getElementsByTagNameNS(ns, localName) {
        return byTagNameNS(this, ns, localName);
    }
    /** Removes this element from its parent. */
    remove() {
        this.parentNode?.removeChild(this);
    }
    cloneNode(deep = false) {
        const el = new Element(this.ownerDocument, this.namespaceURI, this.prefix, this.localName);
        for (const a of this.attributes)
            el.addAttribute(new Attr(this.ownerDocument, a.namespaceURI, a.prefix, a.localName, a.value));
        if (deep)
            for (const c of this.childNodes)
                el.appendChild(c.cloneNode(true));
        return el;
    }
}
export class CharacterData extends Node {
    data;
    constructor(doc, data) {
        super(doc);
        this.data = data;
    }
    get length() {
        return this.data.length;
    }
    get nodeValue() {
        return this.data;
    }
    set nodeValue(v) {
        this.data = v ?? "";
    }
    get textContent() {
        return this.data;
    }
    set textContent(v) {
        this.data = v ?? "";
    }
    remove() {
        this.parentNode?.removeChild(this);
    }
}
export class Text extends CharacterData {
    nodeType = 3;
    get nodeName() {
        return "#text";
    }
    cloneNode() {
        return new Text(this.ownerDocument, this.data);
    }
}
export class CDATASection extends Text {
    nodeType = 4;
    get nodeName() {
        return "#cdata-section";
    }
    cloneNode() {
        return new CDATASection(this.ownerDocument, this.data);
    }
}
export class Comment extends CharacterData {
    nodeType = 8;
    get nodeName() {
        return "#comment";
    }
    cloneNode() {
        return new Comment(this.ownerDocument, this.data);
    }
}
export class ProcessingInstruction extends CharacterData {
    nodeType = 7;
    target;
    constructor(doc, target, data) {
        super(doc, data);
        this.target = target;
    }
    get nodeName() {
        return this.target;
    }
    cloneNode() {
        return new ProcessingInstruction(this.ownerDocument, this.target, this.data);
    }
}
export class Document extends Node {
    nodeType = 9;
    contentType;
    /** No browsing context: `null`, as for a document from a browser's `DOMParser`… without a window. */
    defaultView = null;
    constructor(contentType = "application/xml") {
        super(null);
        this.contentType = contentType;
    }
    get nodeName() {
        return "#document";
    }
    get documentElement() {
        return this.childNodes.find((c) => c instanceof Element) ?? null;
    }
    get children() {
        const root = this.documentElement;
        return nodeArray(root ? [root] : []);
    }
    getElementsByTagName(qualifiedName) {
        return byTagName(this, qualifiedName);
    }
    getElementsByTagNameNS(ns, localName) {
        return byTagNameNS(this, ns, localName);
    }
    createElement(localName) {
        return new Element(this, null, null, localName);
    }
    createElementNS(ns, qualifiedName) {
        const [prefix, localName] = splitName(qualifiedName);
        const n = ns || null;
        if ((prefix !== null && n === null) ||
            (prefix === "xml" && n !== XML_NS) ||
            (qualifiedName === "xmlns" || prefix === "xmlns") !== (n === XMLNS_NS))
            throw domError(`Invalid namespace for ${qualifiedName}`, "NamespaceError");
        return new Element(this, n, prefix, localName);
    }
    createTextNode(data) {
        return new Text(this, String(data));
    }
    createCDATASection(data) {
        if (data.includes("]]>"))
            throw domError('A CDATA section can\'t contain "]]>"', "InvalidCharacterError");
        return new CDATASection(this, String(data));
    }
    createComment(data) {
        return new Comment(this, String(data));
    }
    createProcessingInstruction(target, data) {
        if (data.includes("?>"))
            throw domError('A processing instruction can\'t contain "?>"', "InvalidCharacterError");
        return new ProcessingInstruction(this, target, String(data));
    }
    importNode(node, deep = false) {
        const copy = node.cloneNode(deep);
        adopt(copy, this);
        return copy;
    }
    cloneNode(deep = false) {
        const doc = new Document(this.contentType);
        if (deep)
            for (const c of this.childNodes)
                doc.appendChild(doc.importNode(c, true));
        return doc;
    }
}
// ──────────────────────────────── serializer ─────────────────────────────────
const escapeText = (s) => s.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;");
const escapeAttr = (s) => s
    .replace(/&/g, "&amp;")
    .replace(/"/g, "&quot;")
    .replace(/</g, "&lt;")
    .replace(/>/g, "&gt;")
    .replace(/\t/g, "&#9;")
    .replace(/\n/g, "&#10;")
    .replace(/\r/g, "&#13;");
/**
 * Serializes a node as XML, like `XMLSerializer` (DOM Parsing): attributes as
 * they are, plus the namespace declarations an element or attribute needs
 * that no ancestor (or attribute of its own) declares.
 */
export class XMLSerializer {
    serializeToString(node) {
        return serialize(node, new Map([["xml", XML_NS]]));
    }
}
function serialize(node, scope) {
    switch (node.nodeType) {
        case 9:
            return node.childNodes.map((c) => serialize(c, scope)).join("");
        case 3:
            return escapeText(node.data);
        case 4:
            return `<![CDATA[${node.data}]]>`;
        case 8:
            return `<!--${node.data}-->`;
        case 7:
            return `<?${node.target} ${node.data}?>`;
    }
    const el = node;
    const inner = new Map(scope);
    for (const a of el.attributes)
        if (a.namespaceURI === XMLNS_NS)
            inner.set(a.prefix === null ? "" : a.localName, a.value || null);
    let attrs = "";
    const declare = (prefix, ns) => {
        if ((inner.get(prefix ?? "") ?? null) === ns || prefix === "xml")
            return;
        inner.set(prefix ?? "", ns);
        attrs += prefix ? ` xmlns:${prefix}="${escapeAttr(ns ?? "")}"` : ` xmlns="${escapeAttr(ns ?? "")}"`;
    };
    declare(el.prefix, el.namespaceURI);
    for (const a of el.attributes)
        if (a.prefix && a.namespaceURI !== XMLNS_NS)
            declare(a.prefix, a.namespaceURI);
    for (const a of el.attributes)
        attrs += ` ${a.name}="${escapeAttr(a.value)}"`;
    const body = el.childNodes.map((c) => serialize(c, inner)).join("");
    return body ? `<${el.tagName}${attrs}>${body}</${el.tagName}>` : `<${el.tagName}${attrs}/>`;
}
//# sourceMappingURL=dom.js.map