#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the embedded server from a prepared Open World bundle on a development host."""

import argparse
import json
from pathlib import Path
import struct
import sys
import tempfile
import zlib


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def get_response(client, request, kind):
    while True:
        response, response_id, body = client.recv()
        if (response, response_id) == (kind, request):
            return body


def chunk(client, x, y, parse):
    request = client.send(4, struct.pack('<iiHH', x, y, 1, 1))
    body = get_response(client, request, 104)
    cx, cy, size = struct.unpack_from('<iiI', body)
    payload = zlib.decompress(body[12:])
    require((cx, cy) == (x, y) and len(payload) == size and payload[:4] == b'GXCK', 'Invalid terrain payload')
    parse(payload)
    get_response(client, request, 105)
    print(f'Terrain segment ({cx}, {cy}) received, partial={bool(payload[6] & 1)}', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('bundle', type=Path)
    parser.add_argument('--live', action='store_true', help='also download public terrain for a small window')
    options = parser.parse_args()
    bundle = options.bundle.resolve()
    protocol = json.loads((bundle / 'versions.json').read_text())['protocol']
    sys.path.insert(0, str(bundle / 'python'))
    import vanguard_openworld
    import vanguard_openworld_artwork

    # Exercise terrain streaming independently of the optional release download.
    vanguard_openworld_artwork.start = lambda _root: None

    with tempfile.TemporaryDirectory(prefix='openworld-test-') as temporary:
        root = Path(temporary) / 'OpenWorld'
        game_data = Path(temporary) / 'GameData'
        game_data.mkdir()
        stop = vanguard_openworld.start(root, game_data, protocol)
        try:
            if options.live:
                from chunkgen import parse
                from testclient import Client, pstr

                client = Client()
                with client.s:
                    request = client.send(3, struct.pack('<dd', 48.43, 19.79) + pstr('Poltár') + struct.pack('<HB', 3, 0))
                    opened = get_response(client, request, 103)
                    x, y = struct.unpack_from('<ii', opened, 24)
                    require((root / 'gamedata/Maps/WorldExploration3/WorldExploration3.map').is_file(), 'No map was generated')
                    require(not (game_data / 'Maps').exists(), 'Open World wrote into the shared game data')
                    chunk(client, x, y, parse)
                    chunk(client, x + 3, y, parse)
                    client.send(7)
        finally:
            stop()
        # A closed session must not hold the port or interfere with the next Play.
        vanguard_openworld.start(root, game_data, protocol)()
    print(f'Open World protocol {protocol} and server restart verified')


if __name__ == '__main__':
    main()
