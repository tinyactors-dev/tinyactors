"""Contracts as XSD (docs/PLAN.md, decision 17): the coordinator runs this once,
from anywhere, to move claims/assessments.xml's links off the files the
conversion removed, then runs integrity-test.py.

  contracts/messages.xml             -> contracts/messages.xsd
  messages.schema.json               -> contracts/messages.xsd
  verify/contracts/processors.xml    -> verify/contracts/processors.xsd
  verify/pilot/contracts/manual-sign-in.xml -> verify/contracts/processors.xsd

A fragment is kept when the XSD has that id (every message type carries its old
xml:id as its id; 'data-types' and 'transport-preconditions' are kept too);
otherwise it is dropped and reported, so no link names a missing anchor. Link
text naming an old file is renamed with it. Any remaining link to a removed
file fails the script before integrity-test.py runs."""
import re,subprocess,sys
from pathlib import Path
from xml.etree import ElementTree as E

root=Path(__file__).resolve().parent.parent
X='{http://www.w3.org/XML/1998/namespace}id'
moves={'contracts/messages.xml':'contracts/messages.xsd','messages.schema.json':'contracts/messages.xsd',
 'verify/contracts/processors.xml':'verify/contracts/processors.xsd','verify/pilot/contracts/manual-sign-in.xml':'verify/contracts/processors.xsd'}
ids={new:{n.get('id') or n.get(X) for n in E.parse(root/new).iter()}-{None} for new in set(moves.values())}
path=root/'claims/assessments.xml';text=path.read_text();dropped=[];count=0
def href(match):
 global count
 prefix,old,fragment=match.group(1),match.group(2),match.group(3)
 new=moves[old];count+=1
 if fragment and fragment[1:] not in ids[new]:dropped.append(old+fragment);fragment=''
 return prefix+new+(fragment or '')
pattern='|'.join(re.escape(old) for old in sorted(moves,key=len,reverse=True))
text=re.sub(r'(href="(?:\.\./)*)('+pattern+r')(#[^"]*)?',href,text)
# Link text and other mentions of the old files.
for old,new in moves.items():text=text.replace(old,new)
text=text.replace('messages.xml / ','messages.xsd / ')
path.write_text(text)
print(f'{count} links moved to the XSD contracts'+(f'; fragments with no anchor dropped: {dropped}' if dropped else ''))
for old in moves:
 assert old not in path.read_text(),'claims/assessments.xml still names '+old
sys.exit(subprocess.run([sys.executable,'integrity-test.py'],cwd=root).returncode)
