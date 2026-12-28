"""Stands between allot-push and a hub: `ingest_tap.py HUB_URL RECORD SANDBOX`.

Prints its own address, passes each push on, and appends its body to RECORD
once it is a valid workfort.allot.v1.IngestRequest.
"""

from http.client import HTTPConnection
from http.server import BaseHTTPRequestHandler, HTTPServer
import json
from pathlib import Path
import sys
from urllib.parse import urlsplit

import hub_proto

hub = urlsplit(sys.argv[1]).netloc
record = Path(sys.argv[2])
request = hub_proto.load(Path(sys.argv[3]))['IngestRequest']


class Tap(BaseHTTPRequestHandler):
    def do_POST(self):
        body = self.rfile.read(int(self.headers['Content-Length']))
        data = json.loads(body)
        # Raises, and so drops the push, for a field the schema doesn't have.
        hub_proto.parse(request, data)
        with record.open('a') as file:
            file.write(json.dumps(data) + '\n')
        connection = HTTPConnection(hub, timeout=15)
        connection.request('POST', self.path, body, {'Authorization': self.headers['Authorization'],
                                                     'Content-Type': 'application/json'})
        answer = connection.getresponse()
        text = answer.read()
        connection.close()
        self.send_response(answer.status)
        self.send_header('Content-Type', 'application/json')
        self.send_header('Content-Length', str(len(text)))
        self.end_headers()
        self.wfile.write(text)

    def log_message(self, *args):
        pass


server = HTTPServer(('127.0.0.1', 0), Tap)
print(f'listening on http://127.0.0.1:{server.server_port}', flush=True)
server.serve_forever()
