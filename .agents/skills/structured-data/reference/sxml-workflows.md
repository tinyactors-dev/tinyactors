# sxml Workflows and Repository Reference

## Contents
- Discovering and querying XML
- Modeling and validating with XSD 1.1 and Schematron
- Updating XML with XQuery Update Facility 3.0
- Ingesting JSON with `json-doc`
- Transforming and generating code with XSLT 4.0
- Real examples in this repository

## Discovering and querying XML

Always run `sxml` via `mise exec -- sxml`.

List top-level structure and distinct element names:
```sh
mise exec -- sxml xpath --context-item=file.xml 'string-join(distinct-values(//*/name()), ", ")'
mise exec -- sxml xpath --context-item=file.xml 'string-join(/*/@* ! (name() || "=" || .), " ")'
```

Inspect matching elements with `sxml xquery`:
```sh
mise exec -- sxml xquery --context-item=tinyscript/spec/tinyscript.xml \
  --expression='//packet[@status="todo"] ! (@id || ": " || title)' --method=text
```

Query across a directory of XML documents using `--collection`:
```sh
mise exec -- sxml xquery --collection=website/sites/tinyscript/content/pages \
  --expression='for $d in collection() return $d/*/@id ! string(.)' --method=text
```

Check well-formedness only:
```sh
mise exec -- sxml check path/to/doc.xml
```

## Modeling and validating with XSD 1.1 and Schematron

Validate an XML document against an XSD 1.1 schema or Schematron rule file:
```sh
mise exec -- sxml validate --schema=tinyscript/spec/tinyscript.xsd tinyscript/spec/tinyscript.xml
mise exec -- sxml validate --schema=docs/adr/packets/packets.sch docs/adr/packets/index.xml
```

Put structural constraints directly in XSD (required attributes, `xs:unsignedByte` for 0..255 bounds, `xs:enumeration` for fixed vocabularies) so invalid edits fail before any consumer runs. Put cross-element and cross-file invariants in Schematron (`*.sch`) or a semantic validator query (`validate.xq`):
```sh
mise exec -- sxml xquery --context-item=tinyscript/spec/tinyscript.xml tinyscript/spec/validate.xq
```

## Updating XML with XQuery Update Facility 3.0

Update a standalone XML/XSD/XSL file in place with `copy ... modify ... return` and `--force --output`:
```xquery
(: update-xsd.xq :)
declare namespace xs = "http://www.w3.org/2001/XMLSchema";
copy $doc := .
modify (
  let $ct := $doc//xs:element[@name = 'intrinsic-object']/xs:complexType
  return insert nodes (
    <xs:attribute name="function-name" type="xs:string" use="required"/>,
    <xs:attribute name="length" type="xs:unsignedByte" use="required"/>
  ) after $ct/xs:attribute[@name = 'spec']
)
return $doc
```

Run it:
```sh
mise exec -- sxml xquery --context-item=spec/tinyscript.xsd --force --output=spec/tinyscript.xsd update-xsd.xq
```

For `tinyscript/spec/tinyscript.xml`, write a pure updating expression (no `copy ... modify`) and apply it with sxml:
```xquery
(: add-packet.xq :)
insert node <decision id="d-example" date="2026-12-06">Text with literal {{braces}}.</decision>
  after //decision[last()]
```
```sh
cd tinyscript
mise exec -- sxml xquery --context-item=spec/tinyscript.xml --force --output=spec/tinyscript.xml /path/to/add-packet.xq
mise exec -- sxml validate --schema=spec/tinyscript.xsd spec/tinyscript.xml
mise exec -- sxml xquery --context-item=spec/tinyscript.xml spec/validate.xq
```

The two checks are the schema and `spec/validate.xq`, which `mise run test` runs too. `mise run spec:update` and `mise run land` are removed (d-land-retired).

## Ingesting JSON with `json-doc`

Read JSON natively in XQuery 4.0 with `json-doc($path)` and emit XML, JSON, CSV, or text — never write Python or Node glue scripts just to convert JSON into XML:
```xquery
declare namespace output = "http://www.w3.org/2010/xslt-xquery-serialization";
declare option output:indent "yes";
declare variable $data external;

let $doc := json-doc(string($data))
return <items count="{count(map:keys($doc))}">{
  for $k in sort(map:keys($doc))
  return <item key="{$k}" value="{$doc($k)}"/>
}</items>
```
```sh
mise exec -- sxml xquery --param=data=input.json --force --output=output.xml convert.xq
```

## Transforming and generating code with XSLT 4.0

Generate C headers, Markdown, HTML, or XML with `sxml transform`:
```sh
mise exec -- sxml transform --force --output=build/instructions.inc \
  tinyscript/spec/instructions.xsl tinyscript/spec/tinyscript.xml
```

Control output serialization inside the stylesheet rather than post-processing with `sed`:
- Plain text / C / Markdown: `<xsl:output method="text" encoding="UTF-8"/>`
- XML without declaration: `<xsl:output method="xml" indent="yes" omit-xml-declaration="yes"/>`
- HTML5: `<xsl:output method="html" html-version="5"/>`

## Real examples in this repository

- **Spec, schema, semantic validator, and C codegen:**
  - `tinyscript/spec/tinyscript.xsd` — XSD 1.1 schema
  - `tinyscript/spec/validate.xq` — cross-file semantic validator (checks C headers, ID blocks, IR types, operators)
  - `tinyscript/spec/import-mdn.xq` — `json-doc(...)` JSON-to-XML catalog importer
  - `tinyscript/spec/instructions.xsl`, `tinyscript/spec/ir.xsl`, `tinyscript/spec/ir-rewrite.xsl` — XSLT 4.0 C code generators
- **Work-packet tracking with XSD + Schematron + XQuery modules:**
  - `docs/adr/packets/packets.xsd`, `docs/adr/packets/packets.sch`, `docs/adr/packets/packets.xqm`, `docs/adr/packets/set-status.xq`, `docs/adr/packets/overview.xsl`
- **Static site pipeline and audits:**
  - `website/sites/tinyscript/render/site.xsl`, `website/sites/tinyscript/render/wip.xq`, `website/sites/tinyscript/render/image.xqm`
  - `site-anatomy/schema/`, `site-anatomy/check.xsl`, `site-anatomy/report.xsl`
