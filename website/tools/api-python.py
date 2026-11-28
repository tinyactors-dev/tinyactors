"""The API reference of a Python module, as XML for render/site.xsl.

mise/api.rb runs it, under the tinyactors the site's examples pin
(their uv.lock), on that module: every public class, function and
constant with its signature and its docstring, read with Python's own
introspection (inspect.signature, __text_signature__, __doc__), and each
class's members in their order. The module's docstring groups them: its
first paragraph is the reference's introduction, the list after "The
application API:" names a group per item ("- Charts. ..."), and each
later paragraph that opens with a title and "(" or ":" ("Operating a
host (...)") is a part of its own. A name belongs to the first group
whose text names it. Docstrings are read as the module writes them:
paragraphs, "- " lists and `code`.

    python -I tools/api-python.py MODULE NAME VERSION > api.xml
"""

import importlib
import inspect
import re
import sys
from xml.sax.saxutils import escape as _escape


def escape(text):
    return _escape(text, {'"': "&quot;"})


def inline(text, names):
    """Running text: `code` set as code, and a name of the module linked."""
    out = []
    at = 0
    for match in re.finditer(r"`([^`]+)`", text):
        out.append(escape(text[at:match.start()]))
        code = match.group(1)
        target = code.split("(")[0]
        if target in names:
            out.append(f'<link anchor="{escape(target)}"><code>{escape(code)}</code></link>')
        else:
            out.append(f"<code>{escape(code)}</code>")
        at = match.end()
    out.append(escape(text[at:]))
    return re.sub(r"\s+", " ", "".join(out))


def blocks(prose, names):
    """Paragraphs (lines up to a blank line or a list) and lists (items
    opening with "- ", their indented lines theirs)."""
    out = []
    paragraph = []
    items = None

    def flush_paragraph():
        nonlocal paragraph
        if paragraph:
            out.append(f"<p>{inline(' '.join(paragraph).strip(), names)}</p>")
        paragraph = []

    def flush_list():
        nonlocal items
        if items:
            out.append("<list>" + "".join(f"<item>{inline(' '.join(item).strip(), names)}</item>" for item in items) + "</list>")
        items = None

    for line in prose.split("\n"):
        if not line.strip():
            flush_paragraph()
            flush_list()
            continue
        item = re.match(r"^\s*- (.*)$", line)
        if item:
            flush_paragraph()
            items = items or []
            items.append([item.group(1)])
        elif items and line.startswith(" "):
            items[-1].append(line.strip())
        else:
            flush_list()
            paragraph.append(line.strip())
    flush_paragraph()
    flush_list()
    return "".join(out)


def doc(obj):
    text = inspect.getdoc(obj) or ""
    return text


def own_doc(owner, name, value):
    """A member's docstring when it is its own, not object's or type's."""
    text = getattr(value, "__doc__", None)
    if not text:
        return ""
    for base in (object, type):
        inherited = getattr(base, name, None)
        if inherited is not None and getattr(inherited, "__doc__", None) == text:
            return ""
    return inspect.cleandoc(text)


def parameters(obj):
    """A callable's parameters as Python writes them, without self."""
    try:
        signature = inspect.signature(obj)
    except (TypeError, ValueError):
        text = getattr(obj, "__text_signature__", None)
        if not text:
            return None
        return re.sub(r"^\(\$\w+,?\s*", "(", text)
    parameters = list(signature.parameters.values())
    if parameters and parameters[0].name in ("self", "cls"):
        signature = signature.replace(parameters=parameters[1:])
    return str(signature)


# Members a reader calls: the public ones, and the protocols a class
# implements (with, async with, await, iteration, comparison).
PROTOCOLS = ("__init__", "__enter__", "__exit__", "__aenter__", "__aexit__", "__await__", "__iter__",
             "__len__", "__call__", "__eq__", "__hash__", "__str__", "__bytes__")


def members(cls, names):
    out = []
    for name, value in vars(cls).items():
        if name.startswith("_") and name not in PROTOCOLS:
            continue
        text = own_doc(cls, name, value)
        if name in PROTOCOLS and not text:
            continue
        if isinstance(value, (classmethod, staticmethod)):
            function = value.__func__
            prefix = f"{cls.__name__}."
        else:
            function = value
            prefix = f"{cls.__name__}." if type(value).__name__ == "classmethod_descriptor" else ""
        if name == "__init__":
            continue  # the class's own signature
        if callable(function) and not isinstance(value, property) and type(value).__name__ != "getset_descriptor":
            signature = f"{prefix}{name}{parameters(getattr(cls, name)) or '(...)'}"
        else:
            signature = name
        anchor = f"{cls.__name__}.{name.strip('_') or name}"
        out.append(f'<member name="{escape(name)}" id="{escape(anchor)}"><signature>{escape(signature)}</signature>'
                   + (f"<doc>{blocks(text, names)}</doc>" if text else "") + "</member>")
    return f"<member-group>{''.join(out)}</member-group>" if out else ""


def signature_of(name, obj):
    if inspect.isclass(obj):
        bases = [base.__name__ for base in obj.__bases__ if base is not object]
        params = None
        if "__init__" in vars(obj) or getattr(obj, "__text_signature__", None):
            params = parameters(obj)
        return f"class {name}" + (f"({', '.join(bases)})" if bases else "") + (f"\n{name}{params}" if params else "")
    if callable(obj):
        return f"{name}{parameters(obj) or '(...)'}"
    return f"{name}: {type(obj).__name__.lstrip('_')}"


def kind_of(obj):
    if inspect.isclass(obj):
        return "class"
    if callable(obj):
        return "function"
    return "const"


def groups_of(module_doc):
    """The module docstring's parts and groups: the introduction, then the
    list after "The application API:", then each paragraph that opens
    with its title."""
    module_doc = re.sub(r":\n\s*\n- ", ":\n- ", module_doc.strip())
    paragraphs = [p for p in re.split(r"\n\s*\n", module_doc) if p.strip()]
    intro = []
    parts = []
    for paragraph in paragraphs:
        heading = re.match(r"^([A-Z][\w ]+?)(?: \([^)]*\))?:\s*(.*)$", paragraph, re.S)
        if heading and not parts and heading.group(2).lstrip().startswith("- "):
            groups = []
            for item in re.split(r"\n(?=- )", heading.group(2).strip()):
                found = re.match(r"^- ([A-Z][\w ]*?)\. (.*)$", item, re.S)
                if found:
                    groups.append({"title": found.group(1), "text": found.group(2)})
            parts.append({"title": heading.group(1), "prose": "", "groups": groups})
        elif heading and parts:
            parts.append({"title": heading.group(1), "prose": heading.group(2),
                          "groups": [{"title": heading.group(1), "text": heading.group(2)}]})
        elif not parts:
            intro.append(paragraph)
        else:
            parts[-1]["prose"] += "\n\n" + paragraph
    return "\n\n".join(intro), parts


def main():
    module_name, name, version = sys.argv[1:4]
    module = importlib.import_module(module_name)
    public = getattr(module, "__all__", None) or [n for n in vars(module) if not n.startswith("_")]
    public = [n for n in public if not inspect.ismodule(getattr(module, n))]
    names = set(public)
    intro, parts = groups_of(module.__doc__ or "")
    placed = {}
    for part in parts:
        for group in part["groups"]:
            group["names"] = []
    for n in public:
        for part in parts:
            group = next((g for g in part["groups"] if re.search(rf"(?<![\w.]){re.escape(n)}(?!\w)", g["text"])), None)
            if group:
                group["names"].append(n)
                placed[n] = group
                break
    # A name the docstring does not name joins its base class's group (an
    # error), else the group of a name it shares its last word with (a
    # store), else of the first name its own docstring names.
    for n in [n for n in public if n not in placed]:
        obj = getattr(module, n)
        bases = [base.__name__ for base in getattr(obj, "__mro__", ())[1:]]
        last = re.findall(r"[A-Z][a-z]+|[A-Z]+(?![a-z])", n)[-1:]
        mentioned = [m.group(0) for m in re.finditer(r"[A-Za-z_]+", (inspect.getdoc(obj) or ""))]
        for candidate in [*bases, *[p for p in placed if last and p.endswith(last[0])], *mentioned]:
            if candidate in placed:
                placed[candidate]["names"].append(n)
                placed[n] = placed[candidate]
                break
    # What still has no group goes in one at the end, which the page names.
    left = [n for n in public if n not in placed]
    if left:
        parts.append({"title": None, "prose": "", "groups": [{"title": None, "text": "", "names": left}]})

    def item(n):
        obj = getattr(module, n)
        text = doc(obj) if (inspect.isclass(obj) or callable(obj) or type(obj).__module__ != "builtins") else ""
        return (f'<item name="{escape(n)}" kind="{kind_of(obj)}" id="{escape(n)}">'
                f"<signature>{escape(signature_of(n, obj))}</signature>"
                + (f"<doc>{blocks(text, names)}</doc>" if text else "")
                + (members(obj, names) if inspect.isclass(obj) else "") + "</item>")

    slug = lambda text: re.sub(r"[^a-z0-9]+", "-", text.lower()).strip("-")
    out = ['<?xml version="1.0" encoding="UTF-8"?>',
           f'<api package="{escape(name)}" version="{escape(version)}" language="python" file="{escape(module_name)}">',
           f"<intro>{blocks(intro, names)}</intro>"]
    for part in parts:
        if part["title"] is None:
            out.append('<part><group id="others">')
            out += [item(n) for n in part["groups"][0]["names"]]
            out.append("</group></part>")
            continue
        title = part["title"][0].upper() + part["title"][1:]
        one = len(part["groups"]) == 1
        prose = part["groups"][0]["text"] if one else part["prose"]
        out.append(f'<part id="{slug(title)}" title="{escape(title)}">' + (f"<doc>{blocks(prose, names)}</doc>" if prose.strip() else ""))
        for group in part["groups"]:
            if not group["names"]:
                continue
            out.append(f'<group id="{slug(group["title"])}" title="{escape(group["title"])}">')
            if not one:
                out.append(f"<doc>{blocks(group['text'], names)}</doc>")
            out += [item(n) for n in group["names"]]
            out.append("</group>")
        out.append("</part>")
    out.append("</api>")
    print("\n".join(out))


main()
