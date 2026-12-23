"""Build one isolated Switch homebrew per pinned libnx revision. Never deploy."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parent
PINS = {
    '4.9.0': ('29f6f4fa7a1a884adce5f7115b66e97baa6661d0', '4541393d0297ab591b15b7397afbc951ae0f8d1e674d5dd79001849af908e1e5'),
    '4.11.1': ('2fc36019d74785dc53e1ed36606e668ad519e249', '5860380f2633744d59f20d7c97e8a097f08ca344a88ecb3cd938edf9177c57b3'),
    '4.12.0': ('7644c9b26099aa2d2145bc72a21ee24190e92085', '433be36f5ab4e21d37f34168cb7072b27a8b07a52f40c26ec13f109ea4a35955'),
}
BUILD = r'''
set -eu
mkdir /tmp/sdk /tmp/app /tmp/src
ln -s "$DEVKITPRO/devkitA64" "$DEVKITPRO/tools" /tmp/sdk/
tar -xzf /source.tar.gz -C /tmp/src --strip-components=1
cd /tmp/src/nx
make -s -j4 lib/libnx.a > /tmp/compiler.log
mkdir /tmp/sdk/libnx
cp -r default_icon.jpg switch.ld switch.specs include lib /tmp/sdk/libnx/
cp -r external/bsd/include /tmp/sdk/libnx/
export DEVKITPRO=/tmp/sdk
cd /tmp/app
cp -r /input/Makefile /input/source .
make -s -B LIBNX_LABEL="$VERSION"
cp build/switch-fs-selftest.nro /out/test.nro
sha256sum /tmp/sdk/libnx/lib/libnx.a > /out/lib.sha
/tmp/sdk/devkitA64/bin/aarch64-none-elf-g++ -dumpfullversion > /out/compiler
'''


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--image', default='devkitpro/devkita64:latest')
    parser.add_argument('--cache', type=Path, default=ROOT / 'build/sdk')
    parser.add_argument('--versions', nargs='+', choices=PINS, default=['4.11.1', '4.12.0'])
    args = parser.parse_args()
    image = subprocess.check_output(['docker', 'image', 'inspect', args.image, '--format', '{{.Id}}'], text=True).strip()
    out = ROOT / 'build/matrix'
    out.mkdir(parents=True, exist_ok=True)
    args.cache.mkdir(parents=True, exist_ok=True)
    records = []
    for version in args.versions:
        commit, digest = PINS[version]
        source = args.cache.resolve() / (commit + '.tar.gz')
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            if not source.exists():
                download = work / 'archive.tar.gz'
                with download.open('xb') as stream:
                    subprocess.run(['gh', 'api', 'repos/switchbrew/libnx/tarball/' + commit], stdout=stream, check=True)
                if sha(download) != digest:
                    raise ValueError('Unexpected source archive digest for ' + version)
                with source.open('xb') as stream:
                    stream.write(download.read_bytes())
            if sha(source) != digest:
                raise ValueError('Invalid cached archive ' + str(source))
            print('Building libnx', version, commit, flush=True)
            subprocess.run(['docker', 'run', '--rm', '--network', 'none', '--read-only', '--cap-drop', 'ALL',
                            '--security-opt', 'no-new-privileges', '--tmpfs', '/tmp:exec,size=1g',
                            '-v', f'{source}:/source.tar.gz:ro', '-v', f'{ROOT}:/input:ro', '-v', f'{work}:/out',
                            '-e', 'VERSION=' + version, image, 'bash', '-ec', BUILD], check=True)
            data = (work / 'test.nro').read_bytes()
            if data[16:20] != b'NRO0' or b'ASET' not in data or version.encode() not in data:
                raise ValueError('Invalid NRO for ' + version)
            dest = out / f'fs-test-{version}.nro'
            dest.write_bytes(data)
            records.append(dict(libnx=version, commit=commit, image=image, compiler=(work / 'compiler').read_text().strip(),
                                lib_sha256=(work / 'lib.sha').read_text().split()[0], nro=dest.name, sha256=sha(dest)))
    manifest = json.dumps(records, indent=2) + '\n'
    (out / 'versions.json').write_text(manifest, encoding='utf-8')
    with zipfile.ZipFile(out / 'selftest-matrix.zip', 'w', zipfile.ZIP_DEFLATED) as package:
        for row in records:
            name = row['nro']
            package.write(out / name, 'switch/' + name)
    print(manifest)


if __name__ == '__main__':
    main()
