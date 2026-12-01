"""Record a reviewed claim as implemented: assess.py --claims ID... --reason TEXT
--impl HREF [HREF...] --tests SCENARIO_FILE#ID [...] [--profiles "complete"]
[--engines tinyactors-embedded]. HREF and SCENARIO_FILE are relative to the
project (charts/token.scxml#clientCredentials, scenarios/x.xml#case). The
assessment keeps its applicability only when --applicability is not given."""
import argparse,re
from pathlib import Path
from xml.etree import ElementTree as E
from xml.sax.saxutils import escape,quoteattr
root=Path(__file__).resolve().parents[1]
parser=argparse.ArgumentParser()
parser.add_argument('--claims',nargs='+',required=True)
parser.add_argument('--reason',required=True)
parser.add_argument('--impl',nargs='+',required=True)
parser.add_argument('--tests',nargs='+',required=True)
parser.add_argument('--profiles',default='complete')
parser.add_argument('--engines',default='tinyactors-embedded')
parser.add_argument('--applicability',default='authorization-server')
parser.add_argument('--profile',default='complete')
args=parser.parse_args()
reg={c.get('{http://www.w3.org/XML/1998/namespace}id'):c for c in E.parse(root/'claims/registry.xml').getroot()}
path=root/'claims/assessments.xml';text=path.read_text()
for claim in args.claims:
    sha=reg[claim].find('{urn:corpo:claims}source').get('sha256')
    impl=''.join('\n    <h:a rel="implementation" href="../'+h+'">'+escape(h.split('/')[-1].replace('.scxml#',' / ').replace('#',' / '))+'</h:a>' for h in args.impl)
    tests=''.join('\n    <c:test id="'+t.split('#')[1]+'" href="../'+t+'" engines="'+args.engines+'" profiles="'+args.profiles+'" />' for t in args.tests)
    new=('  <c:assessment claim="'+claim+'" status="green" review="complete" applicability="'+args.applicability+'" source-sha256="'+sha+'" profile="'+args.profile+'">\n    <c:reason>'
         +escape(args.reason)+'</c:reason>'+impl+tests+'\n  </c:assessment>\n')
    m=re.search(r'  <c:assessment claim="'+re.escape(claim)+r'"[^>]*>.*?</c:assessment>\n',text,re.S)
    if not m:raise SystemExit('no assessment for '+claim)
    text=text[:m.start()]+new+text[m.end():]
path.write_text(text);E.parse(path);print(len(args.claims),'claims recorded')
