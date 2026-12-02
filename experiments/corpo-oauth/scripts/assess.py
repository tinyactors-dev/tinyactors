"""Record a reviewed claim as implemented: assess.py --claims ID... --reason TEXT
--impl HREF [HREF...] --tests SCENARIO_FILE#ID [...] [--profiles "complete"]
[--engines tinyactors-embedded]. HREF and SCENARIO_FILE are relative to the
project (charts/token.scxml#clientCredentials, scenarios/x.xml#case). The
assessment keeps its applicability only when --applicability is not given.

--add records a claim that has no assessment yet (a newly imported
specification's paragraph) instead of refusing it. --status grey records a
claim as context: no implementation or test, an applicability from
build-progress.py's CONTEXT set, profile "shared". --file writes another
assessments file (a copy, to check a script before the coordinator merges it)."""
import argparse,re
from pathlib import Path
from xml.etree import ElementTree as E
from xml.sax.saxutils import escape,quoteattr
root=Path(__file__).resolve().parents[1]
parser=argparse.ArgumentParser()
parser.add_argument('--claims',nargs='+',required=True)
parser.add_argument('--reason',required=True)
parser.add_argument('--impl',nargs='+',default=[])
parser.add_argument('--tests',nargs='+',default=[])
parser.add_argument('--status',choices=['green','grey'],default='green')
parser.add_argument('--add',action='store_true')
parser.add_argument('--file',default='claims/assessments.xml')
parser.add_argument('--profiles',default='complete')
parser.add_argument('--engines',default='tinyactors-embedded')
parser.add_argument('--applicability',default='authorization-server')
parser.add_argument('--profile',default='complete')
args=parser.parse_args()
if args.status=='green' and (not args.impl or not args.tests):parser.error('a green claim needs --impl and --tests')
if args.status=='grey' and (args.impl or args.tests):parser.error('a grey (context) claim has no --impl or --tests')
reg={c.get('{http://www.w3.org/XML/1998/namespace}id'):c for c in E.parse(root/'claims/registry.xml').getroot()}
path=root/args.file;text=path.read_text()
for claim in args.claims:
    sha=reg[claim].find('{urn:corpo:claims}source').get('sha256')
    impl=''.join('\n    <h:a rel="implementation" href="../'+h+'">'+escape(h.split('/')[-1].replace('.scxml#',' / ').replace('#',' / '))+'</h:a>' for h in args.impl)
    tests=''.join('\n    <c:test id="'+t.split('#')[1]+'" href="../'+t+'" engines="'+args.engines+'" profiles="'+args.profiles+'" />' for t in args.tests)
    new=('  <c:assessment claim="'+claim+'" status="'+args.status+'" review="complete" applicability="'+args.applicability+'" source-sha256="'+sha+'" profile="'+(args.profile if args.status=='green' else 'shared')+'">\n    <c:reason>'
         +escape(args.reason)+'</c:reason>'+impl+tests+'\n  </c:assessment>\n')
    m=re.search(r'  <c:assessment claim="'+re.escape(claim)+r'"[^>]*>.*?</c:assessment>\n',text,re.S)
    if not m and args.add:
        end=text.rindex('</c:assessments>');text=text[:end]+new+text[end:];continue
    if not m:raise SystemExit('no assessment for '+claim)
    text=text[:m.start()]+new+text[m.end():]
path.write_text(text);E.parse(path);print(len(args.claims),'claims recorded')
