from pathlib import Path
from xml.etree import ElementTree as E
root=Path(__file__).parent;S='http://www.w3.org/2005/07/scxml';H='http://www.w3.org/1999/xhtml';E.register_namespace('',S);E.register_namespace('h',H)
mappings={}
for assessment in E.parse(root/'claims/assessments.xml').getroot():
 targets=[]
 for link in assessment.iter('{'+H+'}a'):
  if link.get('rel')=='implementation':
   file,state=link.get('href').rsplit('#',1);targets.append((Path(file).stem,state))
 mappings[assessment.get('claim')]=targets

for path in (root/'charts').glob('*.scxml'):
 tree=E.parse(path)
 for parent in tree.iter():
  for child in list(parent):
   if child.tag=='{'+H+'}aside' and child.get('class')=='specification-links':parent.remove(child)
 for claim,targets in mappings.items():
  for chart,state in targets:
   if path.stem!=chart:continue
   node=next(n for n in tree.iter() if n.get('id')==state);aside=next((n for n in node if n.tag=='{'+H+'}aside' and n.get('class')=='specification-links'),None)
   if aside is None:aside=E.SubElement(node,'{'+H+'}aside',{'class':'specification-links'})
   p=E.SubElement(aside,'{'+H+'}p');E.SubElement(p,'{'+H+'}a',{'rel':'specification','href':'../claims/registry.xml#'+claim}).text=claim
 E.indent(tree);tree.write(path,encoding='utf-8',xml_declaration=True)
print('Annotated',sum(len(v) for v in mappings.values()),'chart claim links')
