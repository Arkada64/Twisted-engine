"""Whole players (server, lobby, link, match) as programs of their own against the real server.  test_lobby.py <server> <pc>"""
import hashlib, json, os, re, socket, ssl, subprocess, sys, tempfile, threading, time
SERVER, PC = map(os.path.abspath, sys.argv[1:3]); PORT = 17790; bad = 0
def ok(b, what, more=''):
    global bad; bad += not b; print('ok  ' if b else 'FAIL', what, more if not b else '', flush=True)
class P:
    def __init__(s, name, at): s.l = []; s.p = subprocess.Popen([PC, at, name], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1); threading.Thread(target=lambda: [s.l.append(x.strip()) for x in s.p.stdout], daemon=True).start()
    def say(s, c): s.p.stdin.write(c + '\n'); s.p.stdin.flush()
    def state(s): return next((x for x in reversed(s.l) if x.startswith('STATE')), '')
    def play(s): return {int(a): (int(b), int(c), d) for a, b, c, d in re.findall(r'(\d+):(\d+)/(\d+)/(\w+)', next((x for x in reversed(s.l) if x.startswith('PLAY')), ''))}
    def host(s, n, t=10): # the match's own host, settled among the players
        e = time.time() + t
        while time.time() < e:
            if next((x for x in reversed(s.l) if x.startswith('HOST')), '') == f'HOST {n}': return True
            time.sleep(.01)
        return False
    def wait(s, r, t=15):
        e = time.time() + t
        while time.time() < e:
            if re.search(r, s.state()): return True
            time.sleep(.05)
        return False
d = tempfile.mkdtemp(); json.dump({'port': PORT, 'listen': '127.0.0.1', 'data': d + '/data', 'requests_per_second': 1000, 'names_per_hour': 1000}, open(d + '/config.json', 'w'))
srv = subprocess.Popen([SERVER, '-config', d + '/config.json'], cwd=d, stderr=open(d + '/log', 'w')); time.sleep(1); all_ = []
try:
    cert = hashlib.sha256(ssl.PEM_cert_to_DER_cert(ssl.get_server_certificate(('127.0.0.1', PORT)))).hexdigest(); at = f'127.0.0.1:{PORT}#{cert}'
    x = P('Stranger', f'127.0.0.1:{PORT}#' + '0' * 64); ok(x.wait('not our server'), 'another certificate: refused, nothing sent', x.l); ok('Stranger' not in open(d + '/log').read(), 'the server never heard the name'); x.p.kill()
    # a server that has our address but answers junk
    a, b, c, e = all_ = [P(n, at) for n in ('Axel', 'MrGrimm', 'Axel', 'Needles')]; ok(all(p.wait('^STATE 2 ') for p in all_), 'four players are in', [p.l for p in all_]); ok(sorted(p.state().split()[2] for p in (a, c)) == ['Axel', 'Axel-2'], 'the same name twice: one gets another')
    if 'https' in sys.argv:  # only the server connection: opens no port of its own
        [p.say('quit') for p in all_]; time.sleep(3); ok(all(p.p.poll() == 0 for p in all_), 'they close cleanly'); print('https:', bad, 'failed'); sys.exit(bad > 0)
    a.say('create Friday night'); ok(a.wait('^STATE 3 .*players 1'), 'a match is made', a.l)
    for n, p in enumerate((b, c, e)): p.say('join'); ok(p.wait(f'^STATE 3 .*players {n + 2}'), f'player {n + 2} joins', p.l)
    a.say('start'); ok(all(p.wait('players 4 .*playing') for p in all_), 'it starts for everybody'); time.sleep(4)
    ok(all(len(p.play()) == 3 and all(v[0] > 8 and v[1] > 20 and v[2] == 'direct' for v in p.play().values()) for p in all_), 'everybody gets everybody\'s car and events', [p.play() for p in all_])
    a.say('crash'); t = time.time(); ok(all(p.host(1) for p in (b, c, e)), 'the host crashes: the match has a new host', [p.l[-3:] for p in all_]); print(f'      after {time.time() - t:.1f} s'); ok(all(p.wait('host 1 players 3 .*playing', 20) for p in (b, c, e)), 'the host crashes: the next one takes over', [p.state() for p in all_]); print(f'      after {time.time() - t:.1f} s')
    q = [p.play() for p in (b, c, e)]; time.sleep(3); w = [p.play() for p in (b, c, e)]; ok(all(set(y) == set(z) - {0} and all(z[k][0] > y[k][0] and z[k][1] > y[k][1] for k in y if k in z and k) for y, z in zip([{k: v for k, v in y.items() if k} for y in q], w)), 'and the match goes on', (q, w))
    b.say('leave'); ok(b.wait('^STATE 2 ') and c.wait('host 2 players 2'), 'the new host leaves too', (b.state(), c.state())); f = P('Late', at); all_.append(f); f.wait('^STATE 2 '); f.say('join'); ok(f.wait('players 3 .*playing') and c.wait('players 3'), 'somebody joins a running match', f.l); time.sleep(3); ok(len(f.play()) == 2 and all(v[1] > 10 for v in f.play().values()), 'and gets everything from then on', f.l[-3:])
    srv.kill(); t = c.play(); time.sleep(3); z = c.play(); ok(all(z[k][0] > t[k][0] for k in t if k in z and z[k][2] == 'direct') and any(z[k][0] > t[k][0] for k in t if k in z), 'the server dies: the players play on for now', (t, z))
    ok(all('Sanitizer' not in ' '.join(p.l) and 'runtime error' not in ' '.join(p.l) for p in all_), 'no memory error', [y for p in all_ for y in p.l if 'rror' in y][:5])
    for p in (c, e, f): p.say('quit')
    time.sleep(3); ok(all(p.p.poll() == 0 for p in (c, e, f)), 'they close cleanly', [(p.p.poll(), p.l[-2:]) for p in (c, e, f)])
finally:
    srv.kill(); [p.p.kill() for p in all_ if p.p.poll() is None]
print('lobby:', bad, 'failed'); sys.exit(bad > 0)
