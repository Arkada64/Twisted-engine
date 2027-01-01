"""Matches in the local network: every player a program of his own, all on this PC (127.0.0.1).  test_lan.py <pc>"""
import os, re, random, socket, subprocess, sys, threading, time
PC = os.path.abspath(sys.argv[1]); bad = 0; everybody = []
def ok(b, what, more=''):
    global bad; bad += not b; print('ok  ' if b else 'FAIL', what, more if not b else '', flush=True)
class P:
    def __init__(s, name, port, loss=0):
        s.l = []; s.p = subprocess.Popen([PC, f'lan:{port}:{loss}', name], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1); everybody.append(s)
        threading.Thread(target=lambda: [s.l.append(x.strip()) for x in s.p.stdout], daemon=True).start()
    def say(s, *c):
        for x in c: s.p.stdin.write(x + '\n')
        s.p.stdin.flush()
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
            time.sleep(.03)
        return False
def match(n, port, loss=0):
    a = [P(f'P{i}xx', port, loss) for i in range(n)]; a[0].say('create LAN'); ok(a[0].wait('^STATE 3 .*players 1'), 'a match is made', a[0].l)
    for i, p in enumerate(a[1:]): p.say('join'); ok(p.wait(f'^STATE 3 .*players {i + 2}'), f'player {i + 2} joins', p.l)
    return a
def everything(a): return all(len(p.play()) == len(a) - 1 and all(v[0] > 5 and v[1] > 15 and v[2] == 'direct' for v in p.play().values()) for p in a)
def more(a, t=3):
    q = [p.play() for p in a]; time.sleep(t); w = [p.play() for p in a]; own = [int(re.search(r'slot (\d)', p.state())[1]) for p in a]
    return all(k in y and k in z and z[k][0] > y[k][0] and z[k][1] > y[k][1] for i, (y, z) in enumerate(zip(q, w)) for k in own if k != own[i]), (own, q, w)
try:
    a = match(8, 17900); late = P('Ninth', 17900); late.wait('^STATE 2 .*list 1'); late.say('join'); ok(late.wait('is full'), 'a ninth is refused', late.l); late.say('quit')
    a[3].say('say hello there'); time.sleep(.6); ok(all('CHAT P3xx: hello there' in p.l for p in a), 'chat in the lobby', [p.l[-3:] for p in a])
    for p in a[1:]: p.say('ready')
    ok(all(p.wait('ready 7') for p in a), 'everybody sees who is ready', [p.state() for p in a]); a[0].say('start'); ok(all(p.wait('players 8 .*playing') for p in a), 'it starts for everybody'); time.sleep(5)
    ok(everything(a), 'eight players: everybody gets everybody\'s car and events', [p.play() for p in a])
    a[0].say('crash'); t = time.time(); ok(all(p.host(1) for p in a[1:]), 'the host crashes: the match has a new host', [p.l[-3:] for p in a]); print(f'      after {time.time() - t:.1f} s'); ok(all(p.wait('host 1 players 7 .*playing', 25) for p in a[1:]), 'the host crashes: the next one takes over', [p.state() for p in a]); print(f'      after {time.time() - t:.1f} s'); time.sleep(1)
    g, m_ = more(a[1:]); ok(g, 'and the match goes on', m_)
    a[5].say('say still here'); time.sleep(.6); ok(all('CHAT P5xx: still here' in p.l for p in a[1:]), 'chat while it runs'); ok(all([x for x in p.l if x.startswith('CHAT *')][-2:] == ['CHAT * P0xx left the game', 'CHAT * Host migrating: ' + ('you are' if p is a[1] else 'P1xx is') + ' the new host'] for p in a[1:]), 'the news in the chat, once', [[x for x in p.l if 'CHAT' in x] for p in a[1:]])
    a[1].say('leave'); t = time.time(); ok(all(p.wait('host 2 players 6 .*playing', 5) for p in a[2:]), 'the new host leaves: handed over', [p.state() for p in a[2:]]); print(f'      after {time.time() - t:.1f} s')
    a[1].wait('^STATE 2 .*list 1', 15); a[1].say('join'); ok(a[1].wait('host 2 players 7 .*playing'), 'he comes back into the running match, at its new host', a[1].l[-4:])
    a[2].say('crash'); a[3].say('crash'); t = time.time(); ok(all(p.host(4) for p in a[4:] + [a[1]]), 'two crash at once: the match has a new host', [p.l[-3:] for p in a]); print(f'      after {time.time() - t:.1f} s'); ok(all(p.wait('host 4 players 5 .*playing', 40) for p in a[4:] + [a[1]]), 'two crash at once: the third in line takes over', [p.state() for p in a[4:] + [a[1]]]); print(f'      after {time.time() - t:.1f} s')
    a[5].say('leave'); ok(a[4].wait('players 4 ', 3), 'a player leaves: gone at once', a[4].state()); a[4].say('kick P6xx'); ok(a[6].wait('^STATE 2 .*removed', 5) and a[4].wait('players 3 '), 'somebody is kicked', a[6].l[-3:]); a[6].wait('list 1'); a[6].say('join'); time.sleep(2); ok('^STATE 2' and a[6].state().startswith('STATE 2'), 'and stays out', a[6].l[-3:])
    a[4].say('stop'); ok(all(p.wait('ready 0(?!.*playing)') for p in (a[4], a[7], a[1])), 'back to the lobby', [p.state() for p in a]); a[7].say('ready'); ok(a[4].wait('ready 1'), 'ready again'); a[4].say('setup 3'); ok(a[4].wait('ready 0') and a[7].wait('ready 0'), 'new settings: everybody has to say it anew', (a[4].state(), a[7].state())); time.sleep(1.5); ok('ready 0' in a[4].state(), 'and it stays so', a[4].state())
    for p in a: p.p.poll() is None and p.say('quit')
    # A password.
    b = [P('Host', 17920), P('Right', 17920), P('Wrong', 17920)]; b[0].say('secret Käse7', 'create Secret'); b[0].wait('^STATE 3'); [p.wait('list 1') for p in b[1:]]
    b[2].say('secret kaese', 'join'); ok(b[2].wait('Wrong password'), 'a wrong password', b[2].l); b[2].say('secret', 'join'); time.sleep(1); ok('Wrong password' in b[2].state() and b[0].wait('players 1 '), 'none at all', b[2].l); b[1].say('secret Käse7', 'join'); ok(b[1].wait('^STATE 3 .*players 2'), 'the right one', b[1].l)
    # Junk from somebody in the network: at the door and at everybody's own ports.
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.bind(('127.0.0.1', 0)); s.settimeout(1); r = random.Random(4)
    ports = {17920 + i for i in range(4)}
    if os.path.exists('/proc'):
        ino = {}
        for p in b:
            for f in os.listdir(f'/proc/{p.p.pid}/fd'):
                try: ino[os.readlink(f'/proc/{p.p.pid}/fd/{f}')] = 1
                except OSError: pass
        for l in open('/proc/net/udp').read().split('\n')[1:]:
            w = l.split()
            if w and f'socket:[{w[9]}]' in ino: ports.add(int(w[1].split(':')[1], 16))
    head = lambda signed=0: b'TWL1' + bytes([signed]) + r.randbytes(16); s.sendto(head() + b'{"t":"find"}', ('127.0.0.1', 17920)); seed = s.recv(2000); ok(b'"match"' in seed and b'K\xc3\xa4se7' not in seed, 'the door answers', seed)
    words = [seed[21:], b'{"t":"find"}', b'{"t":"hello","id":1,"r":"' + b'a' * 32 + b'"}', b'{"t":"in","slot":1,"key":"00"}', b'{"t":"cookie","r":"","n":"x"}', b'{"t":"state","term":9,"version":9,"host":1,"people":[["x",1,true,"8.8.8.8:1"]]}', b'[' * 900, b'{"t":' * 200]
    for i in range(60000):
        w = bytearray(r.choice(words)); [w.__setitem__(r.randrange(len(w)), r.randrange(256)) for _ in range(r.choice((0, 0, 1, 3, 30)))]
        x = head(r.randrange(2)) + bytes(w) if r.random() < .8 else (b'TWD1' if r.random() < .5 else b'') + r.randbytes(r.randrange(1400)); s.sendto(x[:r.choice((9999, 9999, 20, 22, 60))], ('127.0.0.1', r.choice(list(ports))))
        if i % 500 == 0: time.sleep(.005)
    time.sleep(1); ok(all(p.p.poll() is None for p in b) and 'players 2 ' in b[0].state() and 'players 2 ' in b[1].state(), f'60000 junk packets at {len(ports)} ports: nobody cares', [p.l[-3:] for p in b])
    b[0].say('start'); b[1].wait('playing'); time.sleep(3); ok(everything(b[:2]), 'and the match starts and runs', [p.play() for p in b[:2]])
    for p in b: p.say('quit')
    # A bad network: 20 % lost, 20-60 ms late.
    c = match(4, 17940, 20); c[0].say('start'); ok(all(p.wait('players 4 .*playing') for p in c), '20 % lost: it starts'); time.sleep(5); ok(everything(c), 'and everything arrives', [p.play() for p in c]); c[0].say('leave'); ok(all(p.wait('host 1 players 3 .*playing') for p in c[1:]), 'the host leaves: handed over', [p.state() for p in c])
    time.sleep(1); g, m_ = more(c[1:]); ok(g, 'the match goes on', m_)
    for p in c: p.say('quit')
    time.sleep(3); codes = [p.p.poll() for p in everybody]; ok(all(x in (0, 9) for x in codes), 'all close cleanly', codes)
    ok(all('Sanitizer' not in ' '.join(p.l) and 'runtime error' not in ' '.join(p.l) for p in everybody), 'no memory error', [y for p in everybody for y in p.l if 'rror' in y][:5])
finally: [p.p.kill() for p in everybody if p.p.poll() is None]
print('lan:', bad, 'failed'); sys.exit(bad > 0)
