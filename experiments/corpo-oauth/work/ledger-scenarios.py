"""Writes scenarios/ledger.xml and scenarios/lab-ledger.xml from the ledger
stream's tests: each '// case: ID' comment in ledger-test.mjs and
lab-ledger-test.mjs starts a case, every check('NAME', ...) after it (or
check('ID','NAME', ...) in the lab test) is one of its checks, and CLAIMS below
names the claims each case proves. Run from the project directory:
python3 work/ledger-scenarios.py"""
import re,json
from pathlib import Path
from xml.sax.saxutils import escape,quoteattr
root=Path(__file__).resolve().parents[1]
CLAIMS=json.loads((root/'work/ledger-cases.json').read_text())
def unescape(s):return re.sub(r"\\(.)",r"\1",s)
def write(test,out):
    path=root/test
    if not path.exists():return
    cases={};order=[];current=None
    for line in path.read_text().splitlines():
        m=re.search(r'//\s*case:\s*([A-Za-z][\w.-]*)',line)
        if m:
            current=m.group(1)
            if current not in cases:cases[current]=[];order.append(current)
        for m in re.finditer(r"check\('((?:[^'\\]|\\.)*)'(?:\s*,\s*'((?:[^'\\]|\\.)*)')?",line):
            if m.group(2) is not None and test.startswith('lab-'):case,name=unescape(m.group(1)),unescape(m.group(2))
            else:case,name=current,unescape(m.group(1))
            if case is None:raise SystemExit('check before any case: '+name)
            if case not in cases:cases[case]=[];order.append(case)
            if name not in cases[case]:cases[case].append(name)
    xml=["<?xml version='1.0' encoding='utf-8'?>",'<t:feature-suite xmlns:h="http://www.w3.org/1999/xhtml" xmlns:t="urn:corpo:tests" profile="complete" version="1">']
    for case in order:
        if not cases[case]:continue
        xml.append('  <t:scenario xml:id="'+case+'">')
        xml.append('    <h:section>')
        for claim in CLAIMS.get(case,[]):xml.append('      <h:a rel="specification" href="../claims/registry.xml#'+claim+'">'+claim+'</h:a>')
        xml.append('    </h:section>')
        for name in cases[case]:xml.append('    <t:check name='+quoteattr(name)+' />')
        xml.append('  </t:scenario>')
    xml.append('</t:feature-suite>\n')
    (root/out).write_text('\n'.join(xml));print(out,len([c for c in order if cases[c]]),'cases',sum(len(v) for v in cases.values()),'checks')
write('ledger-test.mjs','scenarios/ledger.xml')
write('lab-ledger-test.mjs','scenarios/lab-ledger.xml')
