# The source fingerprint evidence is stamped with: a hash of the inputs listed
# in fingerprint-inputs.json (testing/source-fingerprint.mjs computes the same).
from pathlib import Path
import glob,hashlib,json
root=Path(__file__).parent
inputs=json.loads((root/'fingerprint-inputs.json').read_text())
paths={p for p in inputs['files'] if (root/p).is_file()}
for pattern in inputs['patterns']:
    paths.update(p for p in glob.glob(pattern,root_dir=root,recursive=True) if (root/p).is_file())
h=hashlib.sha256()
for p in sorted(paths):h.update(p.encode()+b'\0'+(root/p).read_bytes()+b'\0')
print(h.hexdigest())
