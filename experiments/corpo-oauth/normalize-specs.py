from pathlib import Path
from xml.etree import ElementTree as E
import subprocess,os
root=Path(__file__).parent
sxml=os.environ.get('SXML_BIN',str(root/'.tools/sxml') if (root/'.tools/sxml').exists() else str(root.parent/'tools/sxml-0.2.0-x86_64-linux/sxml') if (root.parent/'tools/sxml-0.2.0-x86_64-linux/sxml').exists() else 'sxml')
for item in E.parse(root/'specs/catalog.xml').getroot():
 id=item.attrib['id'];raw=root/'specs/raw'/id;meta=E.parse(str(raw)+'.meta.xml').getroot().attrib
 file=raw
 if meta['format']=='text':
  file=Path(str(raw)+'.normalized.txt');file.write_text(raw.read_text().replace('\f',''))
 args=[sxml,'xquery','queries/import-spec.xq','--force','-o','specs/xml/'+id+'.xml']
 for key,value in dict(file=str(file),format=meta['format'],id=id,title=item.attrib['title'],url=meta['url'],sha=meta['sha256']).items():args+=['--param',key+'='+value]
 r=subprocess.run(args,cwd=root,capture_output=True,text=True)
 if r.returncode:raise RuntimeError(id+': '+r.stderr)
 print(id,'normalized')
subprocess.run([sxml,'xquery','--collection=specs/xml','queries/extract-claims.xq','--force','-o','claims/registry.xml'],cwd=root,check=True)
subprocess.run([sxml,'xquery','queries/parse-lines.xq','--param','file='+str(root/'specs/raw/rfc7636.normalized.txt'),'--force','-o','specs/pkce-lines.xml'],cwd=root,check=True)
print('Claims and ixml line tree generated')
