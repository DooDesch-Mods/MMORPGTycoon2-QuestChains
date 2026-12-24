"""Pack the built mod and its public documents into dist/MT2QuestChains-<version>-windows-x64.zip."""
from pathlib import Path
import hashlib
import json
import zipfile

ROOT = Path(__file__).resolve().parents[1]
MOD_ID = 'doodesch.quest-chains'
DOCUMENTS = ('README.md', 'CHANGELOG.md', 'LICENSE.md', 'THIRD_PARTY_NOTICES.md', 'licenses/MT2Framework-LICENSE',
             'licenses/nlohmann-json-LICENSE.MIT')


def main():
    built = ROOT / 'build/package' / MOD_ID
    manifest = json.loads((ROOT / 'mod.json').read_text(encoding='utf-8'))
    files = {manifest['entry']: built / manifest['entry'], 'mod.json': ROOT / 'mod.json'}
    files |= {name: ROOT / name for name in DOCUMENTS}
    missing = [str(path) for path in files.values() if not path.is_file()]
    if missing:
        raise SystemExit('error: missing ' + ', '.join(missing))
    if manifest['version'].encode() not in files[manifest['entry']].read_bytes():
        raise SystemExit(f'error: the DLL is not version {manifest["version"]}; build again')
    target = ROOT / 'dist' / f'MT2QuestChains-{manifest["version"]}-windows-x64.zip'
    target.parent.mkdir(exist_ok=True)
    with zipfile.ZipFile(target, 'w', zipfile.ZIP_DEFLATED) as archive:
        for name, path in files.items():
            archive.write(path, f'mods/{MOD_ID}/{name}')
    print(f'{target} sha256={hashlib.sha256(target.read_bytes()).hexdigest()}')


if __name__ == '__main__':
    main()
