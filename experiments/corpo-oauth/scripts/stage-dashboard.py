"""Stage the inspector for publishing as an artifact: build/dashboard/ holds
dashboard.html (the page's content, without the document skeleton the host adds),
style.css, app.js and data/, and files.json lists the published paths.
Run python3 build-progress.py first."""
from pathlib import Path
import json,re,shutil
root=Path(__file__).resolve().parents[1]
out=root/'build/dashboard'
shutil.rmtree(out,ignore_errors=True);out.mkdir(parents=True)
html=(root/'inspector/index.html').read_text()
head=re.search(r'<head>(.*?)</head>',html,re.S).group(1)
body=re.search(r'<body>(.*)</body>',html,re.S).group(1)
title=re.search(r'<title>.*?</title>',head).group(0)
page=title.replace('Corpo · Standards Observatory','OAuth Standards Observatory')+'\n<link rel="stylesheet" href="style.css">\n'+body
(out/'dashboard.html').write_text(page)
for name in ['style.css','app.js']:shutil.copy2(root/'inspector'/name,out/name)
shutil.copytree(root/'inspector/data',out/'data',ignore=shutil.ignore_patterns('package.json'))
# Artifact hosting accepts XML files with no processing instruction but the
# leading declaration; the inspector reads none, so they are dropped.
for xml in out.rglob('*'):
 if xml.suffix in ('.xml','.scxml','.xsd','.svg') and xml.is_file():
  text=xml.read_text();declaration=re.match(r'\s*<\?xml[^?]*\?>',text);head=declaration.group(0) if declaration else ''
  body=re.sub(r'<\?(?!xml[\s?])[\s\S]*?\?>','',text[len(head):])
  if body!=text[len(head):]:xml.write_text(head+body)
files=sorted(str(p.relative_to(out)) for p in out.rglob('*') if p.is_file() and p.name!='dashboard.html')
types={'.scxml':'application/xml','.xsd':'application/xml','.md':'text/markdown','':'text/plain'}
entries=[{'path':f,**({'contentType':types[Path(f).suffix]} if Path(f).suffix in types else {})} for f in files]
(root/'build/dashboard-files.json').write_text(json.dumps(entries,separators=(',',':')))
print(len(files),'files,',sum((out/f).stat().st_size for f in files)//1024,'KB')
