"""Lokaler Valora-Mock. Python 3 + Node.js >= 18, keine npm-Pakete."""
import argparse
import json
import re
import subprocess
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qsl, urlsplit

ROOT = Path(__file__).resolve().parents[1]
APP = ROOT / 'app'
lock = threading.Lock()
options = {}
paths = 'set scenes sched channel nfc/learn refill test fantest stopall update/check update/install wifi mqtt restart'.split()


def engine():
    source = (APP / 'index.html').read_text()
    fw = re.search(r'FW_VERSION\s+"([^"]+)"', (ROOT / 'firmware/valora/config.h').read_text())[1]
    script = source.split('<script>')[1].split('// END SIMULATION')[0]
    script += """
let offset=0; const realNow=Date.now;Date.now=()=>realNow()+offset;
const sim=simulation(process.argv[1],process.env.VALORA_MOCK_PASSWORD??require('crypto').randomUUID());
require('readline').createInterface({input:process.stdin}).on('line',line=>{
  const [path,p]=JSON.parse(line);
  if(path==='mock'){
    offset+=p.advance||0;
    Object.assign(sim.st,p.state||{});
    if(p.nfc){
      const n=sim.st.nfc[0], c=sim.st.ch[0];
      n.ok=p.nfc!=='none';n.known=p.nfc==='known';
      n.uid=n.ok&&p.nfc!=='empty'?'04A1B2':'';
      if(n.ok) Object.assign(c,n.known?{scent:'citrus',name:'Zitrus'}:{scent:'',name:n.uid?'unbekannt':'leer'});
    }
  }
  console.log(JSON.stringify(sim.handle(path,p)));
});
"""
    return subprocess.Popen(['node', '-e', script, fw], text=True,
                            stdin=subprocess.PIPE, stdout=subprocess.PIPE)


class Mock(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass  # Keine Formulardaten protokollieren.

    def reply(self, body, code=200, mime='application/json'):
        if not isinstance(body, bytes):
            body = json.dumps(body).encode()
        self.send_response(code)
        self.send_header('Content-Type', mime)
        self.send_header('Content-Length', str(len(body)))
        self.send_header('Access-Control-Allow-Origin', '*')
        self.send_header('Cache-Control', 'no-store')
        self.end_headers()
        try:
            self.wfile.write(body)
        except BrokenPipeError:
            pass

    def do_GET(self):
        path = urlsplit(self.path).path
        if path in ('/', '/klassisch', '/icon.png'):
            file = APP / {'/': 'index.html', '/klassisch': 'klassisch.html', '/icon.png': 'icon.png'}[path]
            return self.reply(file.read_bytes(), mime='image/png' if file.suffix == '.png' else 'text/html; charset=utf-8')
        if path == '/api/state':
            return self.api('state', {})
        self.reply({}, 404)

    def do_POST(self):
        body = self.rfile.read(int(self.headers.get('Content-Length', 0)))
        if self.path == '/mock':
            p = json.loads(body)
            options.update({k: p[k] for k in ('delay', 'fail') if k in p})
            return self.api('mock', p)
        if not self.path.startswith('/api/') or self.path[5:] not in paths:
            return self.reply({}, 404)
        if body and self.headers.get_content_type() != 'application/x-www-form-urlencoded':
            return self.reply({'error': 'Formular erwartet'}, 400)
        self.api(self.path[5:], dict(parse_qsl(body.decode(), keep_blank_values=True)))

    def api(self, path, params):
        if path != 'mock':
            time.sleep(options['delay'] / 1000)
            if options['fail']:
                return self.reply({'offline': True}, 503)
        with lock:
            proc.stdin.write(json.dumps([path, params]) + '\n')
            proc.stdin.flush()
            result = json.loads(proc.stdout.readline())
        self.reply(result, 503 if result.get('offline') else 400 if 'error' in result else 200)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port', type=int, default=3000)
    parser.add_argument('--delay', type=int, default=0, help='Millisekunden')
    parser.add_argument('--fail', action='store_true')
    parser.add_argument('--ap', action='store_true')
    parser.add_argument('--nfc', choices=['known', 'unknown', 'empty', 'none'], default='known')
    args = parser.parse_args()
    options.update(vars(args))
    proc = engine()
    proc.stdin.write(json.dumps(['mock', {'state': {'ap': args.ap, 'power': not args.ap}, 'nfc': args.nfc}]) + '\n')
    proc.stdin.flush()
    assert proc.stdout.readline()
    with ThreadingHTTPServer(('127.0.0.1', args.port), Mock) as server:
        try:
            server.serve_forever()
        finally:
            proc.terminate()
