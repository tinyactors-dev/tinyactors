from pathlib import Path
from xml.etree import ElementTree as E
import hashlib,subprocess,tempfile,os
root=Path(__file__).parent;S='urn:corpo:specs';C='urn:corpo:claims';H='http://www.w3.org/1999/xhtml';X='{http://www.w3.org/XML/1998/namespace}id';SC='http://www.w3.org/2005/07/scxml'
sxml=os.environ.get('SXML_BIN',str(root/'.tools/sxml') if (root/'.tools/sxml').exists() else str(root.parent/'tools/sxml-0.2.0-x86_64-linux/sxml') if (root.parent/'tools/sxml-0.2.0-x86_64-linux/sxml').exists() else 'sxml')
registry=E.parse(root/'claims/registry.xml').getroot();claims={c.get(X):c for c in registry};assert len(claims)==len(registry)
with tempfile.TemporaryDirectory() as temp:
 generated=Path(temp);specs=generated/'specs';specs.mkdir()
 for item in E.parse(root/'specs/catalog.xml').getroot():
  id=item.get('id');raw=root/'specs/raw'/id;meta=E.parse(str(raw)+'.meta.xml').getroot();digest=hashlib.sha256(raw.read_bytes()).hexdigest();assert digest==meta.get('sha256'),id+' raw bytes changed'
  source=raw
  if meta.get('format')=='text':source=generated/(id+'.txt');source.write_text(raw.read_text().replace('\f',''))
  args=[sxml,'xquery','queries/import-spec.xq','-o',str(specs/(id+'.xml'))]
  for k,v in {'file':str(source),'format':meta.get('format'),'id':id,'title':item.get('title'),'url':meta.get('url'),'sha':digest}.items():args+=['--param',k+'='+v]
  subprocess.run(args,cwd=root,check=True,capture_output=True)
  assert (specs/(id+'.xml')).read_bytes()==(root/'specs/xml'/(id+'.xml')).read_bytes(),id+' normalized source differs from raw import'
 subprocess.run([sxml,'xquery','--collection='+str(specs),'queries/extract-claims.xq','-o',str(generated/'registry.xml')],cwd=root,check=True,capture_output=True)
 assert (generated/'registry.xml').read_bytes()==(root/'claims/registry.xml').read_bytes(),'Claim registry differs from the pinned source extraction'
for schema,file in [('claims','claims/registry.xml'),('compatibility','compatibility.xml'),('scenarios','scenarios/oauth21.xml'),('features','scenarios/oidc-features.xml'),('external-scenarios','scenarios/oidf.xml'),('profiles','authorization-profiles.xml'),('parameters','protocol/parameters.xml')]:subprocess.run([sxml,'validate','--schema','schemas/'+schema+'.xsd',file],cwd=root,check=True)
scenarios={n.get(X) for p in (root/'scenarios').glob('*.xml') for n in E.parse(p).iter() if n.tag in ['{urn:corpo:tests}scenario','{urn:corpo:tests}case']}
def review_source(href):
 file,separator,fragment=href.partition('#');source=(root/'claims'/file).resolve()
 assert source.is_relative_to(root.resolve()) and source.is_file(),href
 assert not separator or fragment,href
 return source,fragment
def implementation_link(href):
 source,fragment=review_source(href)
 if source.suffix in {'.scxml','.xml','.xsd'}:
  document=E.parse(source)
  if source.suffix=='.scxml':assert document.getroot().tag=='{'+SC+'}scxml',href
  if fragment:assert fragment in {n.get('id') or n.get(X) for n in document.iter()},href
 else:
  # Documentation and source/config files may be reviewed as a whole. XML
  # anchors are exact IDs; do not silently accept guessed source/doc anchors.
  assert source.suffix in {'.js','.mjs','.md'} and not fragment,href
for p in (root/'scenarios').glob('*.xml'):
 if E.parse(p).getroot().tag=='{urn:corpo:tests}feature-suite':subprocess.run([sxml,'validate','--schema','schemas/features.xsd',str(p)],cwd=root,check=True)
subprocess.run([sxml,'validate','--schema','schemas/assessments.xsd','claims/assessments.xml'],cwd=root,check=True)
assessments=E.parse(root/'claims/assessments.xml').getroot()
assert len({a.get('claim') for a in assessments})==len(assessments),'Duplicate assessment claims'
for assessment in assessments:
 id=assessment.get('claim');assert id in claims,id;assert assessment.get('source-sha256')==claims[id].find('{'+C+'}source').get('sha256'),id
 for test in assessment.findall('{'+C+'}test'):
  assert test.get('id') in scenarios,test.get('id')
  if test.get('href'):
   source,fragment=review_source(test.get('href'))
   assert source.parent==root.resolve()/'scenarios' and source.suffix=='.xml' and fragment==test.get('id'),test.get('href')
   assert any(n.get(X)==fragment and n.tag in {'{urn:corpo:tests}scenario','{urn:corpo:tests}case'} for n in E.parse(source).iter()),test.get('href')
 for link in assessment.iter('{'+H+'}a'):
  if link.get('rel')=='implementation':
   implementation_link(link.get('href'))
for p in (root/'charts').glob('*.scxml'):
 for a in E.parse(p).iter('{'+H+'}a'):
  if a.get('rel')=='specification':assert a.get('href').split('#')[-1] in claims
print('Integrity: '+str(len(E.parse(root/'specs/catalog.xml').getroot()))+' pinned raw sources, deterministic XML/claim extraction, XSD validation and chart/scenario links passed')
