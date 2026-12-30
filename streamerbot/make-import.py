"""Builds the Streamer.bot import text of the DragonCast Stream-Info action.

    python streamerbot/make-import.py

Reads streamerbot/StreamInfoAction.cs and writes data/streamerbot/DragonCast-StreamInfo.txt,
which the DragonCast "Stream Info" dock copies to the clipboard for Streamer.bot's Import.
Format: base64("SBAE" + gzip(export JSON)), as Streamer.bot 1.0.x exports it.
"""

import base64
import gzip
import json
import os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# Fixed ids: importing again replaces the action instead of adding a second one.
# DragonCast calls the action by this id (and name), see src/streamerbot.cpp.
ACTION_ID = '6d0b8c3e-2f4a-4e71-9b5d-1c8e7a3f2d64'
SUBACTION_ID = 'a7e2c95b-4d1f-4b38-8c6a-0f3e9d2b7a51'
NAME = 'DragonCast Stream-Info'
VERSION = '1.2.0'

code = open(os.path.join(ROOT, 'streamerbot', 'StreamInfoAction.cs'), encoding='utf-8').read()
code = code.replace('\r\n', '\n').replace('\n', '\r\n')

export = {
    'meta': {
        'name': NAME,
        'author': 'RedDragonNode',
        'version': VERSION,
        'description': 'Sets stream title and category on Twitch, Kick and YouTube, description and '
                       'visibility of YouTube streams, and searches Twitch categories for the DragonCast "Stream Info" '
                       'dock in OBS. / Setzt Streamtitel und Kategorie auf Twitch, Kick und YouTube sowie '
                       'Beschreibung und Sichtbarkeit von YouTube-Streams und sucht Twitch-Kategorien für das DragonCast-Dock '
                       '„Stream-Info“ in OBS.',
        'autoRunAction': None,
        'minimumVersion': None,
    },
    'data': {
        'actions': [{
            'id': ACTION_ID,
            'queue': '00000000-0000-0000-0000-000000000000',
            'enabled': True,
            'excludeFromHistory': False,
            'excludeFromPending': False,
            'name': NAME,
            'group': 'DragonCast',
            'alwaysRun': False,
            'randomAction': False,
            'concurrent': False,
            'triggers': [],
            'subActions': [{
                'name': 'Set title, category, description and visibility, search categories',
                'description': 'Called by DragonCast over the WebSocket server (DoAction).',
                'references': ['C:\\Windows\\Microsoft.NET\\Framework64\\v4.0.30319\\mscorlib.dll',
                               'C:\\Windows\\Microsoft.NET\\Framework64\\v4.0.30319\\System.dll'],
                'byteCode': base64.b64encode(code.encode('utf-8')).decode('ascii'),
                'precompile': False,
                'delayStart': False,
                'saveResultToVariable': False,
                'saveToVariable': None,
                'id': SUBACTION_ID,
                'weight': 0.0,
                'type': 99999,
                'parentId': None,
                'enabled': True,
                'index': 0,
            }],
            'collapsedGroups': [],
        }],
        'queues': [],
        'commands': [],
        'websocketServers': [],
        'websocketClients': [],
        'timers': [],
    },
    'version': 24,
    'exportedFrom': '1.0.7',
    'minimumVersion': '1.0.0-alpha.1',
}

payload = b'SBAE' + gzip.compress(json.dumps(export, ensure_ascii=False).encode('utf-8'), mtime=0)
out = os.path.join(ROOT, 'data', 'streamerbot', 'DragonCast-StreamInfo.txt')
os.makedirs(os.path.dirname(out), exist_ok=True)
with open(out, 'w', encoding='ascii', newline='') as f:
    f.write(base64.b64encode(payload).decode('ascii'))
print('wrote', os.path.relpath(out, ROOT), len(payload), 'bytes')
