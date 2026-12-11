#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Prepare the pinned Open World source for an isolated Android build."""

import argparse
import ast
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tarfile
import tempfile


MODULE = Path(__file__).resolve().parent
ANDROID = MODULE.parents[1]
HEIGHTMAP = 'Core/GameEngineDevice/Source/W3DDevice/GameClient/HeightMap.cpp'


def git(repo, *args, check=True, stdout=subprocess.PIPE):
    return subprocess.run(['git', '-C', repo, *args], check=check, stdout=stdout)


def fetch(repo, source, revision, branch, *, shallow=False):
    depth = ['--depth=1'] if shallow else []
    git(repo, 'fetch', '--quiet', '--no-tags', *depth, '--', source,
        f'{revision}:refs/heads/{branch}')


def apply(repo, name):
    patch = MODULE / 'patches' / name
    if git(repo, 'apply', '--cached', '--whitespace=nowarn', patch, check=False).returncode:
        raise ValueError(f'{patch.name} needs to be updated for this revision')


def prepare(config, options, output, workspace):
    android = git(ANDROID, 'rev-parse', '--verify', '--end-of-options',
                  f'{options.android_ref}^{{commit}}').stdout.decode().strip()
    revision = options.revision or config['revision']
    if not re.fullmatch(r'[0-9a-f]{40}', revision):
        raise ValueError('Specify the full Open World commit ID')

    mod = workspace / 'mod'
    mod.mkdir()
    git(mod, 'init', '--quiet', '--bare')
    fetch(mod, options.mod_checkout or config['repository'], revision, 'openworld', shallow=True)
    entry = git(mod, 'ls-tree', revision, 'engine').stdout.decode().split()
    if len(entry) != 4 or entry[:2] != ['160000', 'commit'] or entry[3] != 'engine':
        raise ValueError('The selected Open World revision has no engine submodule')
    engine = entry[2]

    engine_source = options.engine_checkout
    if engine_source is None:
        engine_source = workspace / 'upstream-engine'
        engine_source.mkdir()
        git(engine_source, 'init', '--quiet', '--bare')
        fetch(engine_source, config['engineRepository'], engine, 'openworld')

    repo = workspace / 'engine'
    git(workspace, 'clone', '--quiet', '--bare', '--shared', '--no-tags', '--', ANDROID, repo)
    git(repo, 'update-ref', 'refs/heads/android-port', android)
    objects = git(engine_source, 'rev-parse', '--path-format=absolute', '--git-path', 'objects').stdout.decode().strip()
    with (repo / 'objects/info/alternates').open('a') as alternates:
        alternates.write(objects + '\n')
    git(repo, 'update-ref', 'refs/heads/openworld', engine)
    merged = git(repo, '-c', 'merge.conflictStyle=merge', 'merge-tree', '--write-tree',
                 '--name-only', '-z', 'refs/heads/android-port', 'refs/heads/openworld', check=False)
    if merged.returncode not in (0, 1):
        raise ValueError('Git could not merge the Android and Open World engine histories')
    tree, *details = merged.stdout.decode().split('\0')
    git(repo, 'read-tree', tree)
    if merged.returncode == 1:
        conflicts = details[:details.index('')]
        if conflicts != [HEIGHTMAP]:
            raise ValueError('Resolve the new engine conflicts before building:\n' + '\n'.join(conflicts))
        apply(repo, 'heightmap.patch')
    apply(repo, 'engine.patch')
    apply(repo, 'android-launch.patch')
    apply(repo, 'android-weapon-art.patch')
    git(repo, 'diff', '--cached', '--check', android)
    with (output / 'engine.patch').open('wb') as patch:
        git(repo, 'diff', '--cached', '--binary', android, stdout=patch)

    with tempfile.TemporaryFile() as archive:
        git(mod, 'archive', revision, 'LICENSE.md', 'generator', 'worldserver', stdout=archive)
        archive.seek(0)
        with tarfile.open(fileobj=archive) as sources:
            sources.extractall(output / 'python', filter='data')
    subprocess.run(['git', 'apply', MODULE / 'patches/python-embedded.patch'], check=True,
                   cwd=output / 'python', env={**os.environ, 'GIT_CEILING_DIRECTORIES': str(output)})
    for package in ('generator', 'worldserver'):
        (output / 'python' / package / '__init__.py').touch(exist_ok=True)
    for helper in (MODULE / 'python').glob('*.py'):
        shutil.copy(helper, output / 'python')
    artwork = config.get('artwork')
    if artwork and artwork['engine'] == engine:
        (output / 'python/vanguard_openworld_artwork.json').write_text(json.dumps(artwork) + '\n')
    server = output / 'python/worldserver/server.py'
    protocol = next((node.value.value for node in ast.parse(server.read_text()).body
                     if isinstance(node, ast.Assign) and isinstance(node.value, ast.Constant)
                     and any(isinstance(target, ast.Name) and target.id == 'PROTOCOL' for target in node.targets)), None)
    if protocol != config['protocol']:
        raise ValueError(f'Open World protocol is {protocol}; review the engine and launcher handshake before updating')
    metadata = {'android': android, 'openWorld': revision, 'engine': engine, 'protocol': protocol}
    (output / 'versions.json').write_text(json.dumps(metadata, indent=2) + '\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path, help='new directory for generated sources')
    parser.add_argument('--android-ref', default='HEAD')
    parser.add_argument('--revision', help='try a full upstream commit ID without changing upstream.json')
    parser.add_argument('--mod-checkout', type=lambda path: Path(path).resolve(), help='reuse a local Open World checkout')
    parser.add_argument('--engine-checkout', type=lambda path: Path(path).resolve(), help='reuse a local engine checkout')
    options = parser.parse_args()
    output = options.output.resolve()
    if output.exists():
        parser.error(f'{output} already exists')
    output.parent.mkdir(parents=True, exist_ok=True)
    config = json.loads((MODULE / 'upstream.json').read_text())
    try:
        with tempfile.TemporaryDirectory(prefix='.openworld-', dir=output.parent) as temp:
            workspace = Path(temp)
            staged = workspace / 'sources'
            staged.mkdir()
            prepare(config, options, staged, workspace)
            if output.exists():
                raise ValueError(f'{output} already exists')
            staged.rename(output)
    except (ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'Open World: {error}\n')
    print(output)


if __name__ == '__main__':
    main()
