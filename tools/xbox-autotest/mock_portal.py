"""A stand-in for GitHub and an Xbox Device Portal, to test xbox-autotest.ps1 in CI."""
import base64, hashlib, io, json, re, sys, zipfile
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse
PORT, FULL = 8123, 'TLOU.UwpPort_0.0.1.0_x64__test'
buf = io.BytesIO()
with zipfile.ZipFile(buf, 'w') as z:
    z.writestr('TLOUUwp_0.0.1.0_x64.msix', b'main'); z.writestr('Microsoft.VCLibs.x64.14.00.appx', b'dep')
ZIP = buf.getvalue()
S = {'installed': False, 'running': 0, 'files': {}, 'seen': [], 'refuse': 1}
class H(BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def send(self, code, body=b'', kind='application/json'):
        if isinstance(body, dict) or isinstance(body, list): body = json.dumps(body).encode()
        self.send_response(code); self.send_header('Content-Type', kind); self.send_header('Content-Length', str(len(body)))
        self.send_header('Set-Cookie', 'CSRF-Token=abc%2B1; path=/'); self.end_headers(); self.wfile.write(body)
    def handle_any(self):
        u = urlparse(self.path); q = {k: v[0] for k, v in parse_qs(u.query).items()}; p = u.path; m = self.command
        body = self.rfile.read(int(self.headers.get('Content-Length') or 0))
        S['seen'].append(f'{m} {p}')
        if p == '/seen': return self.send(200, S['seen'])
        if p.endswith('/releases'):
            return self.send(200, [{'tag_name': 'xbox-9', 'assets': []}, {'tag_name': 'v1', 'assets': []}, {'tag_name': 'xbox-12', 'assets': [
                {'name': 'tlou-uwp-xbox-12.zip', 'browser_download_url': f'http://127.0.0.1:{PORT}/zip', 'digest': 'sha256:' + hashlib.sha256(ZIP).hexdigest()}]}])
        if p == '/zip': return self.send(200, ZIP)
        if self.headers.get('Authorization') != 'Basic ' + base64.b64encode(b'me:p"w\\1').decode(): return self.send(401)
        if m != 'GET' and self.headers.get('X-CSRF-Token') != 'abc+1': return self.send(403)
        if p == '/': return self.send(200, b'<html>', 'text/html')
        if p == '/api/app/packagemanager/packages':
            return self.send(200, {'InstalledPackages': [{'PackageFullName': FULL, 'PackageRelativeId': 'TLOU.UwpPort_test!App'}] if S['installed'] else []})
        if p == '/api/app/packagemanager/package' and m == 'POST':
            assert b'filename="TLOUUwp_0.0.1.0_x64.msix"' in body and b'filename="Microsoft.VCLibs.x64.14.00.appx"' in body
            S['installed'] = True; return self.send(202)
        if p == '/api/app/packagemanager/state': return self.send(200, {'Success': True, 'Code': 0, 'CodeText': '', 'Reason': ''})
        if p == '/api/filesystem/apps/file':
            assert q['path'] == '\\LocalState' and q['packagefullname'] == FULL
            if m == 'POST': S['files'][q['filename']] = body; return self.send(200)
            if m == 'DELETE': S['files'].pop(q['filename'], None); return self.send(200)
            return self.send(200, S['files'][q['filename']], 'text/plain') if q['filename'] in S['files'] else self.send(404)
        if p == '/api/taskmanager/app':
            assert base64.b64decode(q['package']).decode() == FULL and base64.b64decode(q['appid']).decode() == 'TLOU.UwpPort_test!App'
            assert 'autoplay.txt' in S['files']
            S['running'] = 3; S['files']['app.log'] = b'app log\n'; S['files']['boot.log'] = b'boot log\n'; return self.send(200)
        if p == '/api/resourcemanager/processes':
            S['running'] = max(0, S['running'] - 1)
            return self.send(200, {'Processes': [{'ProcessId': 4, 'ImageName': 'System'}] + ([{'ProcessId': 77, 'PackageFullName': FULL, 'IsRunning': True}] if S['running'] else [])})
        if p == '/ext/screenshot': return self.send(200, b'\x89PNG', 'image/png')
        self.send(404)
    do_GET = do_POST = do_DELETE = handle_any
ThreadingHTTPServer(('127.0.0.1', PORT), H).serve_forever()
