"""Exercise the real projection's claim-specific producer and evidence gates."""
from pathlib import Path
from xml.etree import ElementTree as E
import tempfile,shutil,subprocess,json

root=Path(__file__).resolve().parent
C='urn:corpo:claims';T='urn:corpo:tests';I='urn:corpo:inspection';H='http://www.w3.org/1999/xhtml'
with tempfile.TemporaryDirectory(prefix='corpo-feedback-') as directory:
 target=Path(directory)/'provider'
 shutil.copytree(root,target,ignore=shutil.ignore_patterns('node_modules','data','.keys','.tools','.dashboard*','*.zip','*.sqlite*','*.log','__pycache__','raw'))
 evidence=target/'evidence'
 for p in evidence.glob('*.xml'):p.unlink()
 (evidence/'stages.json').unlink(missing_ok=True)
 shutil.rmtree(evidence/'runs',ignore_errors=True);(evidence/'runs').mkdir()
 stages=json.loads((target/'test-stages.json').read_text());files={stage[0]:stage[1] for stage in stages}
 claims=E.Element('{'+C+'}claims',{'version':'1'})
 for name in ['first','second']:
  claim=E.SubElement(claims,'{'+C+'}claim',{'{http://www.w3.org/XML/1998/namespace}id':name,'spec':'oauth21-17','status':'grey','review':'unreviewed','applicability':'unclassified'})
  E.SubElement(claim,'{'+C+'}source',{'href':'../specs/xml/oauth21-17.xml#fixture','sha256':'0'*64,'path':'fixture'})
  E.SubElement(claim,'{'+C+'}context');E.SubElement(claim,'{'+H+'}blockquote').text='Controlled fixture obligation'
 E.ElementTree(claims).write(target/'claims/registry.xml',encoding='utf-8')
 cases=[
  {'name':'full run all producers','full':True,'expected':('green','green')},
  {'name':'focused exact producer only','expected':('green','yellow')},
  {'name':'focused missing required producer','stages':['Source integrity'],'expected':('yellow','yellow')},
  {'name':'evidence without any producer manifest','stages':[],'expected':('yellow','yellow')},
  {'name':'missing current integrity','stages':['XML scenarios'],'expected':('yellow','yellow')},
  {'name':'missing CLI evidence','missing':'tinyactors-cli','expected':('yellow','yellow')},
  {'name':'CLI evidence when only the embedded runtime is selected','missing':'tinyactors-cli','runtimes':'embedded','expected':('green','yellow')},
  {'name':'missing embedded evidence when only it is selected','missing':'tinyactors-embedded','runtimes':'embedded','expected':('yellow','yellow')},
  {'name':'stale evidence document','stale_evidence':True,'expected':('yellow','yellow')},
  {'name':'stale completed producer manifest','stale_run':True,'expected':('yellow','yellow')},
  {'name':'running producer suite','status':'running','current':'XML scenarios','expected':('yellow','yellow')},
  {'name':'completed producer during unrelated running stage','full':True,'status':'running','current':'Metadata compliance','expected':('green','yellow')},
  {'name':'unknown run status cannot prove completed producer','status':'unknown','expected':('yellow','yellow')},
  {'name':'failed evidence producer','status':'failed','failed':'XML scenarios','expected':('yellow','yellow')},
  {'name':'HTTP claim exact declared runtimes','engines':'tinyactors-embedded xstate','missing':'tinyactors-cli','expected':('green','yellow')},
  {'name':'HTTP claim missing XState','engines':'tinyactors-embedded xstate','missing':'xstate','expected':('yellow','yellow')},
  {'name':'wrong issuer profile','profiles':'oidc-dynamic','evidence_profile':'oauth21','expected':('yellow','yellow')},
  {'name':'matching issuer profile','profiles':'oidc-dynamic','evidence_profile':'oidc-dynamic','expected':('green','yellow')},
  {'name':'source text hash changed','source_mismatch':True,'expected':('yellow','yellow')},
  {'name':'wrong stage file cannot prove producer','wrong_file':True,'expected':('yellow','yellow')},
  {'name':'unmapped file cannot supply evidence','unmapped':True,'expected':('yellow','yellow')},
  {'name':'failed unrelated stage preserves completed producer','stages':['Source integrity','XML scenarios','Metadata compliance'],'status':'failed','failed':'Metadata compliance','expected':('green','yellow')},
  {'name':'later failed producer revokes only its claim','full':True,'later':'failed','expected':('green','yellow')},
  {'name':'later running producer revokes only its claim','full':True,'later':'running','expected':('green','yellow')},
  {'name':'archived focused passes accumulate','accumulate':True,'expected':('green','green')},
  {'name':'latest current pointer supersedes same run archive','full':True,'same_id_failure':True,'expected':('green','yellow')},
  {'name':'claim requires every explicitly referenced producer','requires_both':True,'expected':('yellow','yellow')},
 ]
 for case in cases:
  for p in (evidence/'runs').glob('*.xml'):p.unlink()
  for name in ['test-run.xml','focused-run.xml','xml-scenarios.xml','metadata-compliance.xml','unmapped.xml']:
   (evidence/name).unlink(missing_ok=True)
  assessments=E.Element('{'+C+'}assessments',{'version':'1'})
  for name,scenario in [('first','feedback-first'),('second','feedback-second')]:
   a=E.SubElement(assessments,'{'+C+'}assessment',{'claim':name,'status':'green','review':'complete','applicability':'authorization-server','profile':'shared','source-sha256':('1' if case.get('source_mismatch') and name=='first' else '0')*64})
   E.SubElement(a,'{'+C+'}reason').text='Controlled feedback fixture, not a provider compliance claim.'
   attrs={'id':scenario,'href':'../scenarios/oidc-features.xml#'+scenario}
   if name=='first':
    for field in ['engines','profiles']:
     if field in case:attrs[field]=case[field]
   E.SubElement(a,'{'+C+'}test',attrs)
   if name=='first' and case.get('requires_both'):E.SubElement(a,'{'+C+'}test',{'id':'feedback-second'})
  E.ElementTree(assessments).write(target/'claims/assessments.xml',encoding='utf-8')
  fingerprint=subprocess.check_output(['python3','fingerprint.py'],cwd=target,text=True).strip()
  def manifest(name,selected,status='passed',failed=None,minute=0,current='',filename=None,wrong_file=False,stale=False):
   stamp='2026-11-26T00:'+str(minute).zfill(2)+':00Z'
   run=E.Element('{'+T+'}run',{'id':name,'fingerprint':'stale' if stale else fingerprint,'scope':'focused','status':status,'started':stamp,'updated':stamp,'current':current})
   for stage in selected:E.SubElement(run,'{'+T+'}stage',{'name':stage,'file':'wrong.mjs' if wrong_file and stage=='XML scenarios' else files[stage],'status':'failed' if stage==failed else 'passed'})
   E.ElementTree(run).write(evidence/(filename or 'runs/'+name+'.xml'),encoding='utf-8')
  selected=list(files) if case.get('full') else case.get('stages',['Source integrity','XML scenarios'])
  manifest('base',selected,case.get('status','passed'),case.get('failed'),current=case.get('current',''),wrong_file=case.get('wrong_file',False),stale=case.get('stale_run',False))
  if case.get('later'):manifest('later',['Metadata compliance'],case['later'],'Metadata compliance' if case['later']=='failed' else None,1,'Metadata compliance')
  if case.get('accumulate'):manifest('second',['Metadata compliance'],minute=1)
  if case.get('same_id_failure'):manifest('base',list(files),'failed','Metadata compliance',1,filename='focused-run.xml')
  for file,scenario in [('xml-scenarios.xml','feedback-first'),('metadata-compliance.xml','feedback-second')]:
   attrs={'fingerprint':'stale' if case.get('stale_evidence') and scenario=='feedback-first' else fingerprint}
   if case.get('evidence_profile'):attrs['profile']=case['evidence_profile']
   results=E.Element('{'+T+'}results',attrs)
   for engine in ['tinyactors-cli','tinyactors-embedded','xstate']:
    if engine!=case.get('missing') or scenario!='feedback-first':E.SubElement(results,'{'+T+'}result',{'scenario':scenario,'engine':engine,'status':'passed'})
   E.ElementTree(results).write(evidence/('unmapped.xml' if case.get('unmapped') and scenario=='feedback-first' else file),encoding='utf-8')
  # Each case states the runtimes it requires evidence of: all three unless it says otherwise.
  subprocess.run(['python3','build-progress.py'],cwd=target,check=True,capture_output=True,env={**__import__('os').environ,'CORPO_RUNTIMES':case.get('runtimes','embedded,cli,xstate')})
  projected=E.parse(target/'inspector/data/progress.xml').getroot()
  actual=tuple(c.get('status') for c in projected.find('{'+C+'}claims'))
  assert actual==case['expected'],(case['name'],actual,case['expected'])
  counter=projected.find('{'+I+'}review-progress');assert counter.get('unreviewed')=='0' and counter.get('reviewed')=='2'
  print('Evidence feedback: '+case['name']+' -> '+','.join(actual))
