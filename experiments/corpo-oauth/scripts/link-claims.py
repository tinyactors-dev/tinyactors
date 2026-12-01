"""Add an implementation link to assessments: link-claims.py HREF LABEL CLAIM...
HREF is relative to claims/ (../charts/authorize.scxml#validateScope)."""
import re,sys
from pathlib import Path
path=Path(__file__).resolve().parents[1]/'claims/assessments.xml'
href,label,claims=sys.argv[1],sys.argv[2],sys.argv[3:]
text=path.read_text();done=0
for claim in claims:
    m=re.search(r'(<c:assessment claim="'+re.escape(claim)+r'"[^>]*>\s*<c:reason>.*?</c:reason>)',text,re.S)
    if not m:sys.exit('no assessment for '+claim)
    if 'href="'+href+'"' in text[m.start():text.index('</c:assessment>',m.start())]:continue
    text=text[:m.end()]+'\n    <h:a rel="implementation" href="'+href+'">'+label+'</h:a>'+text[m.end():];done+=1
path.write_text(text);print(done,'links added to',href)
