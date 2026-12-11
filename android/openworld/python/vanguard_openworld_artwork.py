# SPDX-License-Identifier: GPL-3.0-or-later
"""Install the first-person artwork from the matching public Open World release."""

import hashlib
import json
import logging
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import tempfile
import threading
from zipfile import BadZipFile, ZipFile


MANIFEST = 'weapons.txt'
PC_DIRECTORY = ('payload', 'game', 'Data', 'ZeroHourEarth', 'Weapons')


def start(root):
    pin = Path(__file__).with_name('vanguard_openworld_artwork.json')
    if not pin.is_file():
        return
    release = json.loads(pin.read_text(encoding='utf-8'))
    artwork = Path(root) / 'Artwork' / release['sha256']
    os.environ['VANGUARD_OPENWORLD_ART_DIR'] = str(artwork)
    if not (artwork / MANIFEST).is_file():
        threading.Thread(target=download, args=(release, artwork), daemon=True,
                         name='open-world-artwork').start()


def extract(package, destination):
    destination.mkdir()
    count = 0
    size = 0
    with ZipFile(package) as archive:
        for entry in archive.infolist():
            path = PurePosixPath(entry.filename.replace('\\', '/'))
            if path.parts[1:-1] != PC_DIRECTORY or not re.fullmatch(r'weapons\.txt|[a-z0-9_]+\.tga', path.name):
                continue
            size += entry.file_size
            if size > 20 * 1024 * 1024:
                raise ValueError('Open World artwork exceeds the expected size')
            with archive.open(entry) as source, (destination / path.name).open('xb') as output:
                shutil.copyfileobj(source, output)
            count += 1
    if count < 2 or not (destination / MANIFEST).is_file():
        raise ValueError('The release archive has no Open World artwork')


def download(release, artwork):
    import requests

    try:
        artwork.parent.mkdir(parents=True, exist_ok=True)
        for stale in artwork.parent.glob('.download-*'):
            if stale.is_dir() and not stale.is_symlink():
                shutil.rmtree(stale)
        with tempfile.TemporaryDirectory(prefix='.download-', dir=artwork.parent) as temp, \
                tempfile.TemporaryFile(dir=temp) as package:
            digest = hashlib.sha256()
            size = 0
            with requests.get(release['url'], stream=True, timeout=(10, 30)) as response:
                response.raise_for_status()
                for block in response.iter_content(chunk_size=256 * 1024):
                    size += len(block)
                    if size > release['size']:
                        raise ValueError('Open World archive is larger than expected')
                    digest.update(block)
                    package.write(block)
            if size != release['size'] or digest.hexdigest() != release['sha256']:
                raise ValueError('Open World archive checksum mismatch')
            staging = Path(temp) / 'artwork'
            extract(package, staging)
            staging.rename(artwork)
        logging.info('Installed Open World artwork')
    except (OSError, ValueError, BadZipFile, requests.RequestException) as error:
        logging.warning('Could not download Open World artwork: %s', error)
