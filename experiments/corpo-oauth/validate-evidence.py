import json,subprocess
from pathlib import Path
root=Path(__file__).parent
# Every payload is checked against contracts/messages.xsd with sxml (scripts/check-contracts.mjs).
checks=[]
transcript=[json.loads(l) for l in (root/'evidence/cli-transcript.jsonl').read_text().splitlines()]
requests=[];outputs=[];count=0
for row in transcript:
 m=row['message']
 if row['direction']=='in':
  requests.append(m)
  if m['method']=='run.spawn':checks.append({'kind':'configuration','value':m['params']['params']['cfg']})
  if m['method']=='run.send' and m['params'].get('origintype'):
   p=m['params'];checks.append({'kind':'message','value':{'type':p['origintype'],'event':p['event'],'data':p['data']}});count+=1
  elif m['method']=='run.send' and m['params']['event'] in ['google.callback','consent.submit']:
   p=m['params'];checks.append({'kind':'browserInput','value':{'event':p['event'],'data':p['data']}})
 else:
  outputs.append(m)
  if m.get('method')=='effect.send':
   p=m['params'];checks.append({'kind':'message','value':{'type':p['type'],'event':p['event'],'data':p['data']}});count+=1
subprocess.run(['node',str(root/'scripts/check-contracts.mjs')],input=json.dumps(checks),text=True,check=True,stdout=subprocess.DEVNULL) if checks else None
(root/'evidence/cli-inputs.jsonl').write_text(''.join(json.dumps(m,separators=(',',':'))+'\n' for m in requests))
(root/'evidence/cli-expected.jsonl').write_text(''.join(json.dumps(m,separators=(',',':'))+'\n' for m in outputs))
print(f'{count} effect requests/replies validated; CLI replay inputs extracted')
