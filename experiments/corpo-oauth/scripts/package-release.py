#!/usr/bin/env python3
"""Build a clean source/review release without production state or tooling caches."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import xml.etree.ElementTree as E
from zipfile import ZipFile, ZipInfo, ZIP_DEFLATED

ROOT = Path(__file__).resolve().parents[1]
DIRECTORIES = {'charts','protocol','generated','contracts','schemas','queries','docs','examples','scripts','testing','scenarios','claims','specs','diagrams','inspector','evidence','conformance'}
SUFFIXES = {'.ixml','.jpg','.jpeg','.mjs','.js','.json','.xml','.scxml','.xsd','.xq','.md','.txt','.py','.sh','.ts','.css','.html','.svg','.jsonl','.yaml','.yml','.png','.webp'}
EXCLUDED = {'.git','node_modules','.tools','.keys','.cache','__pycache__','paused-performance'}

def eligible(path):
    relative = path.relative_to(ROOT)
    if path.is_symlink() or any(part in EXCLUDED or part.startswith(('.dashboard','.env')) for part in relative.parts):
        return False
    if any('.sqlite' in part for part in relative.parts) or path.suffix in {'.pem','.key','.p12','.pfx','.db','.log','.bundle','.pyc'}:
        return False
    if len(relative.parts)>1 and relative.parts[0] not in DIRECTORIES:
        return False
    if relative.parts[:2] == ('specs','raw'):
        return True
    return path.suffix in SUFFIXES or path.name in {'LICENSE','NOTICE','THIRD_PARTY_NOTICES','.gitignore','.npmignore'}

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output',required=True)
    parser.add_argument('--allow-dirty',action='store_true',help='create an explicitly unverified development preview')
    args=parser.parse_args()
    commit=subprocess.check_output(['git','rev-parse','HEAD'],cwd=ROOT,text=True).strip()
    dirty=bool(subprocess.check_output(['git','status','--porcelain','--untracked-files=normal'],cwd=ROOT,text=True).strip())
    if dirty and not args.allow_dirty:
        raise SystemExit('Commit the final verified source before packaging')
    fingerprint=subprocess.check_output(['python3','fingerprint.py'],cwd=ROOT,text=True).strip()
    verification=None
    for name in ['evidence/test-run.xml','evidence/focused-run.xml']:
        path=ROOT/name
        if not path.exists():continue
        run=E.parse(path).getroot()
        if run.get('fingerprint')==fingerprint and run.get('status')=='passed':
            verification={'report':name,'scope':run.get('scope','full'),'status':'passed','fingerprint':fingerprint}
            break
    if verification is None and not args.allow_dirty:
        raise SystemExit('No passing verification report matches the current source fingerprint')
    files=sorted(path for path in ROOT.rglob('*') if path.is_file() and eligible(path))
    content={str(path.relative_to(ROOT)):path.read_bytes() for path in files}
    content['RELEASE.json']=(json.dumps({'source_commit':commit,'source_fingerprint':fingerprint,'dirty_preview':dirty or verification is None,'verification':verification,'contents':'Source, runtime, tests, pinned standards, evidence and offline inspector; no production state'},indent=2)+'\n').encode()
    content['SHA256SUMS']=(''.join(hashlib.sha256(value).hexdigest()+'  '+name+'\n' for name,value in sorted(content.items()))).encode()
    output=Path(args.output).resolve()
    if ROOT in output.parents:raise SystemExit('Write the release outside the source tree')
    output.parent.mkdir(parents=True,exist_ok=True)
    with ZipFile(output,'w',ZIP_DEFLATED) as archive:
        for name,value in sorted(content.items()):
            item=ZipInfo('corpo-oauth/'+name,(1980,1,1,0,0,0));item.external_attr=0o100644<<16;item.compress_type=ZIP_DEFLATED
            archive.writestr(item,value)
    print(output)
    print('Source commit '+commit+'; '+str(len(content))+' files; '+str(output.stat().st_size)+' bytes')

if __name__=='__main__':main()
