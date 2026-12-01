#!/usr/bin/env python3
"""Reproduce the pinned, offline diagram dependency; never run its interpreter."""
import argparse
import base64
import hashlib
import io
import json
import shutil
from pathlib import Path
import tarfile
import urllib.request
import xml.etree.ElementTree as E

VERSION = '0.5.1'
URL = 'https://registry.npmjs.org/@tinyactors/scxmljs/-/scxmljs-' + VERSION + '.tgz'
INTEGRITY = 'sha512-L2nqpOWfUohvGOuyXLp+C8XZ3XzIH4F3psdGpCk5kAUkpav8Ri/JToi/h850U2VhDNKPEyVN2SYdyxmJvy1VXA=='
ROOT = Path(__file__).resolve().parents[1] / 'inspector/data/visualization/vendor/scxmljs'

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', action='store_true', help='check existing vendored bytes without network access')
    args = parser.parse_args()
    if args.check:
        manifest = json.loads((ROOT / 'provenance.json').read_text())
        actual = {str(path.relative_to(ROOT)) for path in ROOT.rglob('*') if path.is_file()}
        if actual != set(manifest['files']) | {'provenance.json'}:
            raise SystemExit('Unexpected or missing vendored files')
        for name, digest in manifest['files'].items():
            if hashlib.sha256((ROOT / name).read_bytes()).hexdigest() != digest:
                raise SystemExit('Vendored file differs: ' + name)
        print('Pinned SCXMLJS assets match provenance')
        return
    data = urllib.request.urlopen(URL, timeout=30).read()
    if 'sha512-' + base64.b64encode(hashlib.sha512(data).digest()).decode() != INTEGRITY:
        raise SystemExit('SCXMLJS tarball integrity mismatch')
    if ROOT.exists():
        shutil.rmtree(ROOT)
    ROOT.mkdir(parents=True, exist_ok=True)
    files = {}
    with tarfile.open(fileobj=io.BytesIO(data), mode='r:gz') as archive:
        for item in archive:
            if not item.isfile():
                continue
            name = item.name.removeprefix('package/')
            relative = Path(name)
            if relative.is_absolute() or '..' in relative.parts:
                raise SystemExit('Unexpected tar entry')
            # No execution engines are distributed. The view is handed an inert
            # session; it never dynamically imports either data model.
            if name.startswith('dist/') and name.endswith(('.js', '.css')):
                if name in ('dist/datamodel-quickjs.js', 'dist/datamodel-trusted.js', 'dist/index.js', 'dist/trusted.js'):
                    continue
            elif name not in ('LICENSE', 'THIRD_PARTY_NOTICES', 'package.json'):
                continue
            value = archive.extractfile(item).read()
            if name.startswith('dist/') and name.endswith(('.js', '.css')):
                value = b'\n'.join(line.rstrip(b' \t\r') for line in value.split(b'\n'))
            target = ROOT / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(value)
            files[name] = hashlib.sha256(value).hexdigest()
    for original in ('LICENSE', 'THIRD_PARTY_NOTICES'):
        node = E.Element('license', {'package': '@tinyactors/scxmljs', 'version': VERSION, 'file': original})
        node.text = (ROOT / original).read_text()
        value = E.tostring(node, encoding='utf-8', xml_declaration=True)
        name = original + '.xml'
        (ROOT / name).write_bytes(value)
        files[name] = hashlib.sha256(value).hexdigest()
    (ROOT / 'provenance.json').write_text(json.dumps({
        'package': '@tinyactors/scxmljs', 'version': VERSION, 'license': 'MIT',
        'source': URL, 'integrity': INTEGRITY,
        'distribution': 'JS/CSS trailing whitespace normalized; execution data models, entry points and source maps omitted. Inspector supplies a non-executing session.',
        'files': files,
    }, indent=2) + '\n')
    print('Vendored pinned SCXMLJS ' + VERSION)

if __name__ == '__main__':
    main()
