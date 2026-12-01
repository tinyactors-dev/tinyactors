"""Write build/live-status.json from inspector/data/progress.xml and
evidence/stages.json: the document the dashboard's live layer reads
(live/status in the artifact's database). Usage: live-status.py "what I am doing"."""
from pathlib import Path
from xml.etree import ElementTree as E
import datetime,json,sys
root=Path(__file__).resolve().parents[1]
C='{urn:corpo:claims}'
status={'green':'g','yellow':'y','grey':'x'}
where={'chart':'c','guard':'g','processor':'p','boundary':'b','deployment':'d'}
claims={}
for c in E.parse(root/'inspector/data/progress.xml').getroot().iter(C+'claim'):
    claims[c.get('{http://www.w3.org/XML/1998/namespace}id')]=status.get(c.get('status'),'x')+where.get(c.get('implemented-in',''),'-')
stages=json.loads((root/'evidence/stages.json').read_text())['stages'].values()
counted=[s for s in stages if s['status']!='skipped']
doc={'updated':datetime.datetime.now(datetime.timezone.utc).isoformat(timespec='seconds'),
     'activity':sys.argv[1] if len(sys.argv)>1 else 'Idle',
     'stages':{'passed':sum(s['status']=='passed' for s in counted),'total':len(counted)},
     'claims':claims}
(root/'build').mkdir(exist_ok=True)
(root/'build/live-status.json').write_text(json.dumps(doc,separators=(',',':')))
print(len(claims),'claims,',(root/'build/live-status.json').stat().st_size,'bytes')
