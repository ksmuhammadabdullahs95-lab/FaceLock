#!/usr/bin/env bash
# Linux/macOS equivalent of Get-Models.ps1 (used for local test runs). Verifies SHA-256.
set -euo pipefail
cd "$(dirname "$0")/.."
python3 - <<'PY'
import json, hashlib, os, sys, urllib.request
lock = json.load(open('models/models.lock.json'))
def fetch(item, d):
    os.makedirs(d, exist_ok=True); dest = os.path.join(d, item['name'])
    if os.path.exists(dest) and hashlib.sha256(open(dest,'rb').read()).hexdigest() == item['sha256']:
        print('OK (cached)', item['name']); return
    for url in item['urls']:
        try:
            data = urllib.request.urlopen(url, timeout=120).read()
            if hashlib.sha256(data).hexdigest() == item['sha256']:
                open(dest,'wb').write(data); print('OK (verified)', item['name']); return
            print('hash mismatch from', url)
        except Exception as e: print('failed', url, e)
    sys.exit('could not obtain verified ' + item['name'])
for m in lock['models']: fetch(m, 'models')
for t in lock['testdata']: fetch(t, 'tests/data')
PY
