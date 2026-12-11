# SPDX-License-Identifier: GPL-3.0-or-later
"""Start the world server within the Android game process."""

import importlib
import json
import os
from pathlib import Path
import socket
import struct
import sys
import threading


PORT = 47800


def start(root, game_data, protocol):
    root = Path(root)
    game = Path(game_data)
    config_dir = root / 'worldserver'
    config_dir.mkdir(parents=True, exist_ok=True)
    config = config_dir / 'config.json'
    temporary = config.with_suffix('.tmp')
    temporary.write_text(json.dumps({
        'game_dirs': [str(game / 'GeneralsXPatch'), str(game)],
        'chunk_cache_gb': 1.0,
    }), encoding='utf-8')
    temporary.replace(config)

    # Chaquopy extracts these packages on import. The upstream modules also
    # read template.map and map INI files relative to their source directories.
    importlib.import_module('generator')
    worldserver = importlib.import_module('worldserver')
    server_dir = str(Path(worldserver.__file__).parent)
    if server_dir not in sys.path:
        sys.path.insert(0, server_dir)
    os.environ.setdefault('OPENBLAS_NUM_THREADS', '1')
    import server
    if server.PROTOCOL != protocol:
        raise RuntimeError(f'Open World server protocol {server.PROTOCOL}, expected {protocol}')
    server.prebake.EMBEDDED = True
    service = server.Server(str(root), PORT)
    ready = threading.Event()
    stop = threading.Event()
    worker = threading.Thread(target=service.serve, args=(ready, stop), daemon=True, name='open-world')
    worker.start()

    def close():
        stop.set()
        worker.join(timeout=2)

    try:
        if not ready.wait(2):
            raise RuntimeError('Open World could not listen on its local port')
        with socket.create_connection(('127.0.0.1', PORT), timeout=2) as client:
            client.sendall(struct.pack('<I H I I', 10, 1, 1, protocol))
            with client.makefile('rb') as reply:
                length, kind, request, version = struct.unpack('<I H I I', reply.read(14))
                if length < 10 or (kind, request, version) != (101, 1, protocol):
                    raise RuntimeError('Open World returned an unexpected handshake')
    except (OSError, ValueError, RuntimeError, struct.error):
        close()
        raise
    import vanguard_openworld_artwork
    vanguard_openworld_artwork.start(root)
    return close
