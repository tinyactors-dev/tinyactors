"""Render inspected diagrams from the same canonical charts that execute."""
from pathlib import Path
from xml.etree import ElementTree as E
import hashlib,os,subprocess

root=Path(__file__).resolve().parent
charts=sorted((root/'charts').glob('*.scxml'))
binary=os.environ.get('TINYACTORS_BIN','tinyactors')
I='urn:corpo:inspection';E.register_namespace('i',I)
index=E.Element('{'+I+'}diagrams')
for chart in charts:
 svg=subprocess.check_output([binary,'graph','-f','svg','--chart',chart.stem,*map(str,charts)],cwd=root)
 assert E.fromstring(svg).tag=='{http://www.w3.org/2000/svg}svg',chart.name
 target=root/'diagrams'/(chart.stem+'.svg');tmp=target.with_suffix('.svg.tmp');tmp.write_bytes(svg);os.replace(tmp,target)
 E.SubElement(index,'{'+I+'}diagram',{'chart':chart.stem,'source-sha256':hashlib.sha256(chart.read_bytes()).hexdigest(),'svg-sha256':hashlib.sha256(svg).hexdigest(),'href':'../diagrams/'+target.name})
E.indent(index);E.ElementTree(index).write(root/'evidence/diagrams.xml',encoding='utf-8',xml_declaration=True)
print(f'Diagrams: {len(charts)} SVGs rendered from current executable charts with source and output hashes')
