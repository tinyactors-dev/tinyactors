from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
from xml.etree import ElementTree as E
import subprocess,hashlib,json,time
root=Path(__file__).parent; ns={'s':'urn:corpo:specs'}
items=list(E.parse(root/'specs/catalog.xml').getroot())
def fetch(spec):
 id=spec.attrib['id'];url=spec.attrib['url'];fmt=spec.attrib['format'];path=root/'specs/raw'/id
 if path.exists():return id,'cached'
 r=subprocess.run(['curl','-fLsS','--retry','1','--max-time','40',url],capture_output=True)
 if r.returncode and 'fallback' in spec.attrib:
  url=spec.attrib['fallback'];fmt='text';r=subprocess.run(['curl','-fLsS','--retry','1','--max-time','40',url],capture_output=True)
 if r.returncode:return id,r.stderr.decode()[-200:]
 path.write_bytes(r.stdout)
 E.ElementTree(E.Element('provenance',{'id':id,'url':url,'format':fmt,'sha256':hashlib.sha256(r.stdout).hexdigest(),'downloaded':time.strftime('%Y-%m-%dT%H:%M:%SZ',time.gmtime())})).write(str(path)+'.meta.xml',encoding='utf-8',xml_declaration=True)
 return id,len(r.stdout)
for result in ThreadPoolExecutor(max_workers=6).map(fetch,items):print(*result)
