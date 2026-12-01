"""Stage the OAuth Lab for publishing as an artifact: build/lab/ holds lab.html
(the page's content, without the document skeleton the host adds, with every
chart and scenario inlined as an XML island) and every file it loads at its
published path: the lab's modules, the gateway, the protocol tables, a diagram
of each chart drawn by tinyactors, and the WebAssembly engine.
build/lab-files.json lists them."""
from pathlib import Path
import json,re,shutil,subprocess
root=Path(__file__).resolve().parents[1]
out=root/'build/lab'
shutil.rmtree(out,ignore_errors=True);out.mkdir(parents=True)
def copy(source,target=None):
 target=out/(target or source);target.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(root/source,target)
page=(root/'lab/page.html').read_text()
for name in ['app.js','style.css','world.mjs','scenario.mjs','charts.mjs','actor-host.mjs','processors.mjs','crypto.mjs']:copy('lab/'+name)
for name in ['gateway.mjs','processor-work.mjs','testing/unsafe-fixture-keys.mjs']:copy(name)
for module in sorted((root/'protocol').glob('*.mjs')):
 if module.name in ('transport-core.mjs','profiles.mjs') or module.name.endswith('.generated.mjs'):copy('protocol/'+module.name)
charts=sorted(p.name for p in (root/'charts').glob('*.scxml'))
scenarios=sorted(p.name for p in (root/'lab/scenarios').glob('*.xml'))
# The scenarios in the order a visitor meets them: the upstream story first.
scenarios.sort(key=lambda n:(n!='upstream-login.xml',n))
# The charts, the scenarios and the charts' policy script are XML islands in the
# page, as an SVG would be: each a <script> whose text the HTML parser keeps as
# it is, read by the page through its data-path. No file of them is published.
def island(path,kind,extra=''):
 text=(root/path).read_text()
 if path.endswith(('.scxml','.xml')):
  declaration=re.match(r'\s*<\?xml[^?]*\?>',text);head=declaration.group(0) if declaration else ''
  text=head+re.sub(r'<\?(?!xml[\s?])[\s\S]*?\?>','',text[len(head):])
 if re.search(r'</script',text,re.I):raise SystemExit(path+' holds </script and cannot be inlined')
 return f'<script type="{kind}" data-path="{path}"{extra}>\n{text.strip()}\n</script>'
islands=[island('charts/'+n,'application/scxml+xml',' data-chart') for n in charts]
islands+=[island('lab/scenarios/'+n,'application/xml',' data-scenario') for n in scenarios]
islands.append(island('protocol/policy.js','text/plain'))
block='<div id="sources" hidden>\n'+'\n'.join(islands)+'\n</div>\n'
page=page.replace('<script type="module" src="lab/app.js"></script>',block+'<script type="module" src="lab/app.js"></script>')
(out/'lab.html').write_text(page)
diagrams=out/'lab/diagrams';diagrams.mkdir(parents=True)
for name in charts:
 svg=subprocess.run([str(root/'.tools/tinyactors'),'graph','-f','svg','--theme','auto',str(root/'charts'/name)],capture_output=True,text=True,check=True).stdout
 (diagrams/(name[:-6]+'.svg')).write_text(svg)
engine=root/'node_modules/@tinyactors/wasm'
copy(str(engine.relative_to(root)/'index.mjs'),'vendor/tinyactors-wasm/index.mjs')
copy(str(engine.relative_to(root)/'tinyactors.wasm'),'vendor/tinyactors-wasm/tinyactors.wasm')
for module in sorted((engine/'lib').glob('*.mjs')):copy(str(module.relative_to(root)),'vendor/tinyactors-wasm/lib/'+module.name)
copy(str(engine.relative_to(root)/'LICENSE'),'vendor/tinyactors-wasm/LICENSE')
# Artifact hosting accepts XML files with no processing instruction but the leading declaration.
for xml in out.rglob('*'):
 if xml.suffix=='.svg' and xml.is_file():
  text=xml.read_text();declaration=re.match(r'\s*<\?xml[^?]*\?>',text);head=declaration.group(0) if declaration else ''
  body=re.sub(r'<\?(?!xml[\s?])[\s\S]*?\?>','',text[len(head):])
  if body!=text[len(head):]:xml.write_text(head+body)
files=sorted(str(p.relative_to(out)) for p in out.rglob('*') if p.is_file() and p.name!='lab.html')
types={'.wasm':'application/wasm','':'text/plain'}
entries=[{'path':f,**({'contentType':types[Path(f).suffix]} if Path(f).suffix in types else {})} for f in files]
(root/'build/lab-files.json').write_text(json.dumps(entries,separators=(',',':')))
print(len(files),'files,',sum((out/f).stat().st_size for f in files)//1024,'KB')
