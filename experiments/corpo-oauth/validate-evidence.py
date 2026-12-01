import json
from pathlib import Path
from jsonschema import Draft202012Validator
root=Path(__file__).parent
schema=json.loads((root/'messages.schema.json').read_text());validator=Draft202012Validator(schema)
transcript=[json.loads(l) for l in (root/'evidence/cli-transcript.jsonl').read_text().splitlines()]
requests=[];outputs=[];count=0
for row in transcript:
 m=row['message']
 if row['direction']=='in':
  requests.append(m)
  if m['method']=='run.spawn':Draft202012Validator(schema['$defs']['configuration']).validate(m['params']['params']['cfg'])
  if m['method']=='run.send' and m['params'].get('origintype'):
   p=m['params'];validator.validate({'type':p['origintype'],'event':p['event'],'data':p['data']});count+=1
  elif m['method']=='run.send' and m['params']['event'] in ['google.callback','consent.submit']:
   p=m['params'];Draft202012Validator(schema['$defs']['browserInput']).validate({'event':p['event'],'data':p['data']})
 else:
  outputs.append(m)
  if m.get('method')=='effect.send':
   p=m['params'];validator.validate({'type':p['type'],'event':p['event'],'data':p['data']});count+=1
(root/'evidence/cli-inputs.jsonl').write_text(''.join(json.dumps(m,separators=(',',':'))+'\n' for m in requests))
(root/'evidence/cli-expected.jsonl').write_text(''.join(json.dumps(m,separators=(',',':'))+'\n' for m in outputs))
print(f'{count} effect requests/replies validated; CLI replay inputs extracted')
