"""The whole way in: launcher, browser, Discord (an imitation), our server, and then the game with its pass.  test_login.py <server> <login_pc> <pc>"""
import base64, hashlib, http.server, json, os, re, socket, ssl, subprocess, sys, tempfile, threading, time, urllib.parse, urllib.request, urllib.error
SERVER, LOGIN, PC = map(os.path.abspath, sys.argv[1:4]); PORT, API = 17791, 17792; bad = 0
def ok(b, what, more=''):
    global bad; bad += not b; print('ok  ' if b else 'FAIL', what, more if not b else '', flush=True)
class Run:
    def __init__(s, *a, env=None): s.l = []; s.p = subprocess.Popen(a, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1, env=env); threading.Thread(target=lambda: [s.l.append(x.rstrip()) for x in s.p.stdout], daemon=True).start()
    def say(s, c): s.p.stdin.write(c + '\n'); s.p.stdin.flush()
    def last(s, k): return next((x for x in reversed(s.l) if x.startswith(k)), '')
    def wait(s, r, t=12):
        e = time.time() + t
        while time.time() < e:
            if re.search(r, s.last('STATE')): return True
            time.sleep(.02)
        return False
    def url(s, n):
        e = time.time() + 5
        while time.time() < e:
            u = [x[4:] for x in s.l if x.startswith('URL ')]
            if len(u) >= n: return u[n - 1]
            time.sleep(.02)
        return ''
codes, role = {}, ['5']
class Discord(http.server.BaseHTTPRequestHandler):
    def log_message(s, *a): pass
    def out(s, c, v): b = json.dumps(v).encode(); s.send_response(c); s.send_header('Content-Length', str(len(b))); s.end_headers(); s.wfile.write(b)
    def do_POST(s):
        f = dict(urllib.parse.parse_qsl(s.rfile.read(int(s.headers['Content-Length'])).decode()))
        if s.path == '/oauth2/token/revoke': return s.out(200, {})
        want = codes.pop(f.get('code'), None); got = base64.urlsafe_b64encode(hashlib.sha256(f['code_verifier'].encode()).digest()).rstrip(b'=').decode()
        s.out(200, {'access_token': 'x', 'token_type': 'Bearer'}) if want == (got, f['redirect_uri']) else s.out(400, {'error': 'invalid_grant'})
    def do_GET(s): s.out(200, {'id': '80351110224678912', 'username': 'nelly', 'global_name': 'Nelly B.'} if s.path == '/users/@me' else {'roles': role, 'pending': False})
threading.Thread(target=http.server.ThreadingHTTPServer(('127.0.0.1', API), Discord).serve_forever, daemon=True).start()
def get(u, host=None):
    try: r = urllib.request.urlopen(urllib.request.Request(u, headers={'Host': host} if host else {}), timeout=5); return r.status, r.read().decode()
    except urllib.error.HTTPError as e: return e.code, ''
    except OSError: return 0, ''
def allow(u, code): # the player clicks "Authorize"
    q = dict(urllib.parse.parse_qsl(urllib.parse.urlsplit(u).query)); codes[code] = (q['code_challenge'], q['redirect_uri']); return q
d = tempfile.mkdtemp(); os.mkdir(d + '/data'); open(d + '/data/news.txt', 'w').write('Welcome, testers')
json.dump({'port': PORT, 'listen': '127.0.0.1', 'data': d + '/data', 'requests_per_second': 1000, 'discord': {'client_id': '42', 'server': '777', 'role': '5', 'invite': 'https://discord.gg/abc', 'login_days': 7}}, open(d + '/config.json', 'w'))
def server(): p = subprocess.Popen([SERVER, '-config', d + '/config.json', '-discord-api', f'http://127.0.0.1:{API}'], cwd=d, stderr=open(d + '/log', 'a')); time.sleep(1); return p
srv = server(); runs = []
try:
    at = f'127.0.0.1:{PORT}#' + hashlib.sha256(ssl.PEM_cert_to_DER_cert(ssl.get_server_certificate(('127.0.0.1', PORT)))).hexdigest(); kept = d + '/kept'
    g = Run(PC, at, 'Nobody'); runs.append(g); ok(g.wait('Log in with Discord'), 'the game without the launcher is not let in', g.l)
    l = Run(LOGIN, at, kept); runs.append(l); ok(l.wait('^STATE out .*discord.gg/abc'), 'not logged in at first', l.l)
    l.say('start'); u = l.url(1); q = allow(u, 'goodcode1')
    ok(u.startswith('https://discord.com/oauth2/authorize?') and q['scope'] == 'identify guilds.members.read' and q['code_challenge_method'] == 'S256' and len(q['state']) == 43 and q['redirect_uri'] == 'http://127.0.0.1:7790/discord', 'the browser goes to Discord', u)
    b = q['redirect_uri']; s = q['state']
    ok(get(f'{b}?code=evilcode1&state=wrong')[0] == 404 and get(f'{b}?code=evilcode1')[0] == 404, 'a code with a wrong state is not taken')
    ok(get(f'{b}?code=evilcode1&state={s}', 'evil.example:7790')[0] == 404, 'nor one under another name')
    ok(get(f'{b}?code=evilcode1&state={s}&iss=https%3A%2F%2Fevil.example')[0] == 404 and get(b[:-8] + '/')[0] == 404, 'nor one from somebody else than Discord')
    junk = socket.create_connection(('127.0.0.1', 7790)); junk.send(b'\0' * 9000); junk.close(); ok(l.wait('^STATE browser', 2), 'junk ends nothing', l.l[-3:])
    c, page = get(f'{b}?code=goodcode1&state={s}&iss=https%3A%2F%2Fdiscord.com'); ok(c == 200 and 'close this page' in page and 'goodcode1' not in page, 'the browser says it is done', page)
    ok(l.wait('^STATE in Nelly_B '), 'logged in under the name from Discord', l.l[-3:]); ok(len(open(kept).read()) == 64 and get(b)[0] == 0, 'the log-in is kept and the door is shut again')
    l.say('pass'); e = time.time() + 5
    while not l.last('PASS') and time.time() < e: time.sleep(.02)
    p = l.last('PASS')[5:]; ok(len(p) == 64 and p != open(kept).read() and l.wait('Welcome, testers'), 'a pass for the game, and the news', l.l[-3:])
    env = {**os.environ, 'TMB_PASS': p}; a = Run(PC, at, 'Ignored', env=env); runs.append(a); ok(a.wait('^STATE 2 Nelly_B '), 'the game is in, under that name', a.l)
    a.say('create Test'); ok(a.wait('^STATE 3 .*players 1'), 'and can make a match', a.l[-2:]); a.say('quit'); a.p.wait(8)
    a = Run(PC, at, 'Ignored', env=env); runs.append(a); ok(a.wait('^STATE 2 Nelly_B '), 'ONLINE a second time in the same game', a.l)
    l.say('quit'); l.p.wait(5); l = Run(LOGIN, at, kept); runs.append(l); ok(l.wait('^STATE in Nelly_B '), 'the next start of the launcher needs no browser', l.l)
    time.sleep(1.5); srv.kill(); srv.wait(); l.say('quit'); l = Run(LOGIN, at, kept); runs.append(l); ok(l.wait('^STATE offline') and len(open(kept).read()) == 64, 'the server is off: the log-in is not thrown away', l.l)
    srv = server(); l.say('retry'); ok(l.wait('^STATE in Nelly_B '), 'and is good again afterwards', l.l[-3:])
    open(d + '/data/banned.txt', 'w').write('80351110224678912 cheating\n'); time.sleep(7)
    l.say('pass'); ok(l.wait('^STATE out .*log in again') and open(kept).read() == '', 'banned: out at once, without a restart', l.l[-3:])
    l.say('start'); q = allow(l.url(1), 'goodcode2'); get(f"{q['redirect_uri']}?code=goodcode2&state={q['state']}"); ok(l.wait('^STATE out .*You are banned: cheating'), 'and not in again', l.l[-3:])
    os.remove(d + '/data/banned.txt'); time.sleep(7); role.clear(); l.say('start'); q = allow(l.url(2), 'goodcode3'); get(f"{q['redirect_uri']}?code=goodcode3&state={q['state']}"); ok(l.wait('^STATE out .*not on the list of testers'), 'without the role: not in', l.l[-3:])
    l.say('start'); q = allow(l.url(3), 'x'); get(f"{q['redirect_uri']}?error=access_denied&state={q['state']}"); ok(l.wait('^STATE out .*You said no'), 'the player says no', l.l[-3:])
    l.say('start'); l.url(4); l.say('cancel'); ok(l.wait(r'^STATE out  \|  \|'), 'cancel', l.l[-3:]); l.say('start'); l.url(5); ok(l.wait('took too long', 12), 'nobody answers', l.l[-3:])
    blocks = [socket.socket() for _ in range(2)]; [(x.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1), x.bind(('127.0.0.1', 7790 + i))) for i, x in enumerate(blocks)]; [x.listen() for x in blocks]; l.say('start'); ok('7792' in l.url(6), 'the first doors are taken: the third one', l.l[-2:])
    l.say('quit'); l.p.wait(5); ok(l.p.returncode == 0, 'closing while the browser is open'); log = open(d + '/log').read(); ok('goodcode' not in log and p not in log, 'no secrets in the log', log)
finally:
    srv.kill(); [r.p.kill() for r in runs if r.p.poll() is None]
print('login:', bad, 'failed'); sys.exit(bad > 0)
