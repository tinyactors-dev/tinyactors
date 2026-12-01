"""Validate and replay the recorded primitive transcript against canonical charts."""
from pathlib import Path
from xml.etree import ElementTree as E
import os,subprocess,json

root=Path(__file__).resolve().parent
subprocess.run(['python3','validate-evidence.py'],cwd=root,check=True)
binary=os.environ.get('TINYACTORS_BIN','tinyactors')
command=[binary,'run','--system','corpo','--wall-start','1795680000000000000']
for processor in ['http','crypto','store','clock','audit']:command+=['--io-processor','urn:corpo:'+processor]
command+=[str(p) for p in sorted((root/'charts').glob('*.scxml'))]
replay=subprocess.run(command,cwd=root,input=(root/'evidence/cli-inputs.jsonl').read_text(),text=True,capture_output=True,check=True)
actual=[json.loads(line) for line in replay.stdout.splitlines() if line.strip()]
expected=[json.loads(line) for line in (root/'evidence/cli-expected.jsonl').read_text().splitlines() if line.strip()]
assert len(actual)==len(expected),(len(actual),len(expected))
for index,(left,right) in enumerate(zip(actual,expected)):assert left==right,('Replay divergence',index,left,right)
(root/'evidence/cli-replay.jsonl').write_text(replay.stdout)
fingerprint=subprocess.check_output(['python3','fingerprint.py'],cwd=root,text=True).strip()
result=E.Element('{urn:corpo:tests}replay',{'status':'passed','fingerprint':fingerprint,'messages':str(len(actual))})
E.ElementTree(result).write(root/'evidence/replay.xml',encoding='utf-8',xml_declaration=True)
(root/'evidence/replay-results.json').write_text(json.dumps({'status':'passed','fingerprint':fingerprint,'checks':['Canonical effect requests/replies and browser inputs validate','Recorded primitive replies reproduce every CLI output exactly'],'messages':len(actual)},indent=2))
print(f'CLI replay: {len(actual)} outputs reproduce exactly with recorded I/O replies')
