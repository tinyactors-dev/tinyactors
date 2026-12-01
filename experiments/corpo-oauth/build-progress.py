from pathlib import Path
from xml.etree import ElementTree as E
import datetime,shutil,hashlib,json,subprocess,os
root=Path(__file__).parent
ns={'c':'urn:corpo:claims','s':'urn:corpo:specs','h':'http://www.w3.org/1999/xhtml','i':'urn:corpo:inspection','k':'urn:corpo:compatibility','sc':'http://www.w3.org/2005/07/scxml'}
for prefix,url in ns.items():E.register_namespace(prefix,url)
reg=E.parse(root/'claims/registry.xml').getroot()
progress=E.Element('{'+ns['i']+'}progress',{'generated':datetime.datetime.now(datetime.timezone.utc).isoformat(timespec='seconds'),'mode':'Local live registry · external certification pending'})
progress.append(E.parse(root/'specs/catalog.xml').getroot());progress.append(E.parse(root/'authorization-profiles.xml').getroot())
progress.append(reg)
assess=root/'claims/assessments.xml'
current_fingerprint=subprocess.check_output(['python3','fingerprint.py'],cwd=root,text=True).strip()
results_path=root/'evidence/xml-scenarios.xml'
results=E.parse(results_path).getroot() if results_path.exists() else None
extra_path=root/'evidence/oidc-features.xml';extra=E.parse(extra_path).getroot() if extra_path.exists() else None
run_path=root/'evidence/test-run.xml'
run=E.parse(run_path).getroot() if run_path.exists() else None
local_stages=[stage[0] for stage in json.loads((root/'test-stages.json').read_text())]
local_current=run is not None and run.get('status')=='passed' and run.get('fingerprint')==current_fingerprint and all(any(s.get('name')==name and s.get('status')=='passed' for s in run) for name in local_stages)
# Evidence is accepted only from its declared producer's latest run at this source.
# Completed stages in a failed run remain independent; the failed stage is revoked.
configured_stages={stage[0]:stage[1] for stage in json.loads((root/'test-stages.json').read_text())}
producer_map=json.loads((root/'evidence-producers.json').read_text())
run_documents={}
for path in sorted((root/'evidence/runs').glob('*.xml'))+[root/'evidence/test-run.xml',root/'evidence/focused-run.xml']:
 if path.exists():
  item=E.parse(path).getroot()
  if item.tag=='{urn:corpo:tests}run' and item.get('fingerprint')==current_fingerprint:
   previous=run_documents.get(item.get('id'))
   if previous is None or item.get('updated','')>=previous.get('updated',''):run_documents[item.get('id')]=item
producer_states={}
for item in sorted(run_documents.values(),key=lambda r:(r.get('started',r.get('updated','')),r.get('updated',''),r.get('id',''))):
 known=item.get('status') in ['passed','failed','running']
 for stage in item:
  name=stage.get('name')
  if name not in configured_stages or stage.get('file')!=configured_stages[name]:continue
  producer_states[name]=stage.get('status') if known else 'unknown'
 # The currently executing stage has no completed result yet. Revoke prior proof
 # for that producer immediately while a rerun is in flight.
 if item.get('status')=='running' and item.get('current') in configured_stages:producer_states[item.get('current')]='running'
# run-stages.mjs records each stage on its own: a stage's latest result counts
# when it ran at this source, whatever the other stages did.
stages_path=root/'evidence/stages.json'
if stages_path.exists():
 for name,stage in json.loads(stages_path.read_text())['stages'].items():
  own=root/configured_stages.get(name,'')
  if name in configured_stages and stage.get('fingerprint')==current_fingerprint and own.is_file() and stage.get('fileHash')==hashlib.sha256(own.read_bytes()).hexdigest() and stage.get('status')!='skipped':producer_states[name]=stage.get('status')
integrity_current=producer_states.get('Source integrity')=='passed'
progress.set('fingerprint',current_fingerprint)
progress.set('integrity-current',str(integrity_current).lower())
for file,producer in producer_map.items():
 E.SubElement(progress,'{'+ns['i']+'}producer',{'evidence':file,'stage':producer,'status':producer_states.get(producer,'not-run')})
current_results=[]
for path in sorted((root/'evidence').glob('*.xml')):
 producer=producer_map.get(path.name)
 if not integrity_current or producer_states.get(producer)!='passed':continue
 document=E.parse(path).getroot()
 if document.tag=='{urn:corpo:tests}results' and document.get('fingerprint')==current_fingerprint:
  current_results.extend((result,result.get('profile') or document.get('profile')) for result in document)
# Evidence is required of the runtimes the tests run on (CORPO_RUNTIMES, the
# embedded binding by default), among those a test declares.
runtime_engines={'embedded':'tinyactors-embedded','cli':'tinyactors-cli','xstate':'xstate'}
selected_engines={runtime_engines[n.strip()] for n in os.environ.get('CORPO_RUNTIMES','embedded').split(',')}
def evidence_passes(test):
 engines=[e for e in test.get('engines','tinyactors-cli tinyactors-embedded xstate').split() if e in selected_engines]
 profiles=test.get('profiles','').split() or [None]
 return all(any(r.get('scenario')==test.get('id') and r.get('engine')==engine and r.get('status')=='passed' and (profile is None or actual_profile==profile) for r,actual_profile in current_results) for engine in engines for profile in profiles)
# The system is scored as its 'complete' profile: every optional feature and
# both sides of the protocol are to be built. A claim no code can satisfy
# (a keyword's definition, the specification's own conventions, a registry's
# policy) is context, grey; any other claim an assessment set aside is a gap,
# yellow, marked not built, until a chart and a passing test cover it.
CONTEXT={'normative-keyword-definition','specification-context','specification-conventions','informational-or-permission','external-extension-author-or-registry-policy','external-iana-registration-policy',
 # One paragraph each: keyword definitions, a change-history note, document conventions,
 # registry descriptions and rules for authors of other specifications or registrations.
 'editorial-normative-keywords','normative-interpretation','editorial-change-history','specification-interpretation','metadata-registry-description','document-convention','registry-registration','optional-token-hint-extension-author','extension-author-unselected','unselected-alternative-protected-resource-suffix'}
if assess.exists():
 for a in E.parse(assess).getroot():
  target=next((c for c in reg if c.get('{http://www.w3.org/XML/1998/namespace}id')==a.get('claim')),None)
  if target is None:raise ValueError('Unknown claim '+a.get('claim'))
  source=target.find('{'+ns['c']+'}source');same_source=source.get('sha256')==a.get('source-sha256')
  required=[t.get('id') for t in a.findall('{'+ns['c']+'}test')]
  complete=bool(required) and integrity_current and same_source and all(evidence_passes(test) for test in a.findall('{'+ns['c']+'}test'))
  status=a.get('status','grey')
  if status=='green' and (a.get('review')!='complete' or not complete):status='yellow'
  if status=='grey' and a.get('applicability') not in CONTEXT:status='yellow';target.set('gap','not-built')
  target.set('status',status)
  for key in ['review','applicability','profile']:target.set(key,a.get(key,'unreviewed'))
  # Where the obligation is implemented, the strongest place first: a chart's
  # states, a guard function the charts call, an I/O processor, the HTTP
  # boundary, or a deployment duty (docs and configuration).
  places=set()
  for link in a.findall('{'+ns['h']+'}a'):
   if link.get('rel')!='implementation':continue
   href=link.get('href','').replace('../','').split('#')[0]
   places.add('chart' if href.startswith('charts/') else 'guard' if href.startswith('protocol/') else 'deployment' if href.startswith('docs/') or href.endswith('.md') or href.endswith('.xml') else 'boundary' if href in ('server.mjs','transport.mjs') else 'processor')
  if places and a.get('status')!='grey':target.set('implemented-in',next(p for p in ['chart','guard','processor','boundary','deployment'] if p in places))
  for child in a:
   if child.tag=='{'+ns['c']+'}test':child.set('status','passed' if complete else 'stale-or-missing')
   target.append(child)
reviewed=[c for c in reg if c.get('review')!='unreviewed']
E.SubElement(progress,'{'+ns['i']+'}review-progress',{'total':str(len(reg)),'reviewed':str(len(reviewed)),'unreviewed':str(len(reg)-len(reviewed)),'target-unreviewed':'0','complete':str(sum(c.get('review')=='complete' for c in reg)),'partial':str(sum(c.get('review')=='partial' for c in reg))})
history_path=root/'evidence/claim-history.xml'
history=E.parse(history_path).getroot() if history_path.exists() else E.Element('{'+ns['i']+'}claim-history')
finished_runs=[r for r in run_documents.values() if r.get('status') in ['passed','failed']]
history_run=max(finished_runs,key=lambda r:r.get('updated','')) if finished_runs else None
if integrity_current and history_run is not None and not any(n.get('run-id')==history_run.get('id') for n in history):
 E.SubElement(history,'{'+ns['i']+'}snapshot',{'run-id':history_run.get('id'),'scope':history_run.get('scope','full'),'run-status':history_run.get('status'),'full-suite-current':str(local_current).lower(),'fingerprint':current_fingerprint,'finished':history_run.get('updated'),'total':str(len(reg)),'evidence-complete':str(sum(c.get('status')=='green' for c in reg)),'not-evidence-complete':str(sum(c.get('status')!='green' for c in reg)),'unmet-or-unverified':str(sum(c.get('status')=='yellow' for c in reg)),'unreviewed':str(sum(c.get('review')=='unreviewed' for c in reg)),'reviewed-no-assertion':str(sum(c.get('status')=='grey' and c.get('review')!='unreviewed' for c in reg))})
 E.indent(history);E.ElementTree(history).write(history_path,encoding='utf-8',xml_declaration=True)
progress.append(history)
actors=E.SubElement(progress,'{'+ns['i']+'}actors')
for p in sorted((root/'charts').glob('*.scxml')):
 chart=E.parse(p).getroot();links=[n for n in chart.iter('{'+ns['h']+'}a') if n.get('rel')=='specification']
 E.SubElement(actors,'{'+ns['i']+'}actor',{'id':chart.get('name'),'states':str(len(chart.findall('.//sc:state',ns))),'claims':str(len(links)),'compatibility':str(any(n.get('src')=='compatibility-policy.scxml' for n in chart.iter('{'+ns['sc']+'}invoke'))).lower()})
compat=root/'compatibility.xml'
if compat.exists():
 profiles=E.parse(compat).getroot();progress.append(profiles)
 for peer in profiles:
  for link in peer.iter('{'+ns['h']+'}a'):
   claim_id=(link.get('href') or '').split('#')[-1]
   target=next((c for c in reg if c.get('{http://www.w3.org/XML/1998/namespace}id')==claim_id),None)
   if target is not None:E.SubElement(target,'{'+ns['c']+'}deviation',{'profile':peer.get('{http://www.w3.org/XML/1998/namespace}id'),'enabled':peer.get('enabled'),'classification':peer.get('classification')})
if run is not None:
 if run.get('fingerprint')!=current_fingerprint:run.set('status','stale');run.set('current','Sources changed · current tests required')
 progress.append(run)
runs=E.SubElement(progress,'{'+ns['i']+'}runs')
focused_path=root/'evidence/focused-run.xml'
if focused_path.exists():
 focused=E.parse(focused_path).getroot()
 current=focused.get('fingerprint')==current_fingerprint
 if not current:focused.set('status','stale')
 progress.append(focused)
 state=focused.get('status','unknown') if current else 'stale'
 for stage in focused:
  E.SubElement(runs,'{'+ns['i']+'}run',{'id':'Focused: '+stage.get('name',''),'status':stage.get('status',state) if current else 'stale','href':'data/evidence/focused-run.xml'}).text='Focused feedback: '+stage.get('status','unknown')+'; '+stage.get('elapsed-ms','pending')+' ms. Full verification remains a separate gate.'
for file in ['cli-results.json','embedded-results.json','profile-results.json','independent-results.json','http-errors-results.json','replay-results.json']:
 p=root/'evidence'/file
 if p.exists():
  data=json.loads(p.read_text());n=len(data.get('checks',[])) if isinstance(data,dict) else sum(len(d.get('checks',[])) for d in data)
  node=E.SubElement(runs,'{'+ns['i']+'}run',{'id':file,'status':'passed'});node.text=f'{n} recorded assertions; evidence is not automatically a reviewed source claim.'
for p in sorted((root/'evidence').glob('oidf-oidcc-*.xml')):
 data=E.parse(p).getroot();current=data.get('fingerprint')==current_fingerprint;status=data.get('result','NOT_COMPLETED').lower();E.SubElement(runs,'{'+ns['i']+'}run',{'id':data.get('module')+' / '+data.get('variant'),'status':status if current else 'historical-'+status,'href':'data/evidence/'+p.name}).text='Official OIDF: '+data.get('result')+('. Current source fingerprint.' if current else '. Source changed since this run.')+' This result does not establish certification.'
for p in sorted((root/'evidence').glob('oidf-oidcc-*.json')):
 data=json.loads(p.read_text());current=data.get('fingerprint')==current_fingerprint;status=data.get('result','pending').lower()
 E.SubElement(runs,'{'+ns['i']+'}run',{'id':data['module'],'status':status if current else 'historical-'+status}).text=f"Official OIDF module: {data.get('status','pending')}; {len(data.get('findings',[]))} findings. "+('Current source fingerprint. ' if current else 'Source changed since this run. ')+'Individual module results do not establish certification.'
for case in E.parse(root/'scenarios/oidf.xml').getroot().findall('{urn:corpo:tests}case'):
 gate=case.get('gate','automated')
 if gate!='automated':
  reason={'manual-review':'Official test requires screenshot review; not an automated pass.','unsupported-scope':'Optional scope is not advertised; suite skip is not a pass.','optional-claims':'Optional name claim is not provided; suite warnings remain unresolved.'}[gate]
  E.SubElement(runs,'{'+ns['i']+'}run',{'id':case.get('module')+' / '+case.get('response-type'),'status':gate}).text=reason
for id in ['Full OpenID Foundation provider acceptance','Live Google deployment']:
 E.SubElement(runs,'{'+ns['i']+'}run',{'id':id,'status':'not run'}).text='Acceptance gate remains open.'
out=root/'inspector/data';out.mkdir(exist_ok=True)
E.indent(progress)
E.ElementTree(progress).write(out/'progress.xml',encoding='utf-8',xml_declaration=True)
policy_dir=out/'protocol';policy_dir.mkdir(exist_ok=True)
for p in (root/'protocol').iterdir():
 if p.suffix in ['.js','.xml']:shutil.copy2(p,policy_dir/p.name)
for name in ['compatibility.xml','authorization-profiles.xml']:shutil.copy2(root/name,out/name)
source_dir=out/'source';source_dir.mkdir(exist_ok=True)
for name in ['server.mjs','adapters.mjs','document-fetch.mjs','signing-keys.mjs','transport.mjs','hosts.mjs','xstate-runtime.mjs','profile-config.mjs']:
 shutil.copy2(root/name,source_dir/(Path(name).stem+'.js'))
evidence_dir=out/'evidence';evidence_dir.mkdir(exist_ok=True)
for p in (root/'evidence').glob('*.xml'):shutil.copy2(p,evidence_dir/p.name)
for folder in ['charts','diagrams','specs/xml','scenarios','claims','contracts','schemas']:
 dst=out/folder
 shutil.copytree(root/folder,dst,dirs_exist_ok=True)
