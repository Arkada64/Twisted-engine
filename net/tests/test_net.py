"""Real networks without anybody to test with: every player is a PC of its own (Linux network namespaces), with switches, home routers and the
internet between them. Needs root and Linux; nothing leaves this PC.  test_net.py <server> <pc> [lan|internet|home]"""
import hashlib, json, os, re, ssl, subprocess, sys, tempfile, threading, time
SERVER, PC = map(os.path.abspath, sys.argv[1:3]); only = sys.argv[3] if len(sys.argv) > 3 else ''; bad = 0; spaces = []; players = []; other = []
def ok(b, what, more=''):
    global bad; bad += not b; print('ok  ' if b else 'FAIL', what, more if not b else '', flush=True)
def sh(c, must=True):
    r = subprocess.run(c, shell=True, capture_output=True, text=True)
    if must and r.returncode: raise SystemExit(f'{c}\n{r.stderr}')
    return r.stdout
class Box: # a PC, router or switch
    n = 0
    def __init__(s, name): Box.n += 1; s.name = f'tw{os.getpid() % 10000}{name}'; sh(f'ip netns add {s.name}'); spaces.append(s.name); s.run('ip link set lo up')
    def run(s, c, must=True): return sh(f'ip netns exec {s.name} sh -c "{c}"', must)
class Switch(Box):
    def __init__(s, name): super().__init__(name); s.run('ip link add name sw type bridge'); s.run('ip link set sw up'); s.k = 0
    def plug(s, box, address, card):
        s.k += 1; Box.n += 1; a, b = f'twa{Box.n}', f'twb{Box.n}'; sh(f'ip link add name {a} type veth peer name {b}'); sh(f'ip link set {a} netns {s.name}'); sh(f'ip link set {b} netns {box.name}')
        s.run(f'ip link set {a} master sw && ip link set {a} up'); box.run(f'ip link set {b} name {card} && ip addr add {address}/24 brd + dev {card} && ip link set {card} up'); return a
class Player:
    def __init__(s, box, name, at='network'):
        s.box = box; s.l = []; s.p = subprocess.Popen(['ip', 'netns', 'exec', box.name, PC, at, name], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1); players.append(s)
        threading.Thread(target=lambda: [s.l.append(x.strip()) for x in s.p.stdout], daemon=True).start()
    def say(s, *c):
        try: s.p.stdin.write('\n'.join(c) + '\n'); s.p.stdin.flush()
        except OSError: pass
    def state(s): return next((x for x in reversed(s.l) if x.startswith('STATE')), '')
    def play(s): return {int(a): (int(b), int(c), d) for a, b, c, d in re.findall(r'(\d+):(\d+)/(\d+)/(\w+)', next((x for x in reversed(s.l) if x.startswith('PLAY')), ''))}
    def slot(s): return int(re.search(r'slot (\d)', s.state())[1])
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
def gather(a, title):
    a[0].wait('^STATE 2'); a[0].say('create ' + title); ok(a[0].wait('^STATE 3 .*players 1'), title + ': a match is made', a[0].l)
    for i, p in enumerate(a[1:]): p.wait('^STATE 2'); p.say('join'); ok(p.wait(f'^STATE 3 .*players {i + 2}'), f'{title}: player {i + 2} joins', p.l[-6:])
    a[0].say('start'); ok(all(p.wait('playing') for p in a), title + ': it starts for everybody', [p.state() for p in a])
def flows(a, what, t=4): # everybody gets everybody's cars and events
    q = [p.play() for p in a]; time.sleep(t); w = [p.play() for p in a]; own = [p.slot() for p in a]
    ok(len(set(own)) == len(a) and all(k in z and z[k][0] > y.get(k, (0, 0))[0] + 2 and z[k][1] > y.get(k, (0, 0))[1] + 5 for i, (y, z) in enumerate(zip(q, w)) for k in own if k != own[i]), what, (own, q, w)); return w
def ways(a, w): own = [p.slot() for p in a]; return {(i, k): w[i].get(own[k], (0, 0, 'none'))[2] for i in range(len(a)) for k in range(len(a)) if i != k}
def finish(a): [p.say('quit') for p in a]; time.sleep(1.5); [p.p.kill() for p in a if p.p.poll() is None]

def lan():
    sw = Switch('s'); vpn = Switch('v'); pcs = [Box(f'p{i}') for i in range(4)]; plug = [sw.plug(b, f'192.168.50.{10 + i}', 'eth0') for i, b in enumerate(pcs)]
    vpn.plug(pcs[1], '10.8.0.2', 'tun0'); vpn.plug(pcs[2], '10.8.0.3', 'tun0') # two of them are also in another network together
    a = [Player(b, f'Pc{i}x') for i, b in enumerate(pcs)]; gather(a, 'LAN'); w = flows(a, 'LAN: four PCs on one switch, everything arrives'); ok(all(x == 'direct' for x in ways(a, w).values()), 'LAN: all straight to each other', ways(a, w))
    ok(all(len([x for x in p.l if 'list 2' in x]) == 0 for p in a), 'LAN: a match is listed once, though it is found in two networks')
    sw.run(f'ip link set {plug[0]} down'); t = time.time(); ok(all(p.host(1) for p in a[1:]), 'LAN: cable pulled: the match has a new host', [p.l[-3:] for p in a]); print(f'      after {time.time() - t:.1f} s'); ok(all(p.wait('host 1 players 3 .*playing', 25) for p in a[1:]), 'LAN: the host\'s cable is pulled: the next one takes over', [p.state() for p in a]); print(f'      after {time.time() - t:.1f} s'); flows(a[1:], 'LAN: the match goes on')
    ok(a[0].wait('players 1 ', 25), 'LAN: the old host is alone', a[0].state()); sw.run(f'ip link set {plug[0]} up'); time.sleep(3); a[0].say('leave'); ok(a[0].wait('^STATE 2 .*list 1', 15), 'LAN: cable back in, he leaves and sees the match', a[0].state()); a[0].say('join'); ok(a[0].wait('host 1 players 4 .*playing'), 'LAN: and comes back into it', a[0].l[-4:]); ok(a[0].host(1), 'LAN: he knows who the host is now', a[0].l[-4:]); flows([a[1], a[2], a[3], a[0]], 'LAN: everything arrives again', 5); finish(a)

def internet():
    net = Switch('i'); srv = Box('srv'); net.plug(srv, '203.0.113.1', 'eth0'); d = tempfile.mkdtemp(); json.dump({'port': 7780, 'listen': '0.0.0.0', 'data': d + '/data', 'requests_per_second': 1000, 'names_per_hour': 1000}, open(d + '/config.json', 'w'))
    s = subprocess.Popen(['ip', 'netns', 'exec', srv.name, SERVER, '-config', d + '/config.json'], cwd=d, stderr=open(d + '/log', 'w')); other.append(s); time.sleep(1.5)
    cert = srv.run("python3 -c 'import ssl,hashlib;print(hashlib.sha256(ssl.PEM_cert_to_DER_cert(ssl.get_server_certificate((chr(49)+chr(50)+chr(55)+chr(46)+chr(48)+chr(46)+chr(48)+chr(46)+chr(49),7780)))).hexdigest())'").strip(); at = '203.0.113.1:7780#' + cert
    k = [10]
    igd = {}
    def home(n, strict=False, pcs=1, upnp='', outside=''): # a router that lets nobody in; strict: another port for every address it talks to; upnp: it opens ports when asked ('permanent': only without a time limit)
        k[0] += 1; r = Box(f'r{n}'); net.plug(r, f'203.0.113.{k[0]}', 'wan'); sw = Switch(f'h{n}'); sw.plug(r, '192.168.1.1', 'lan'); r.run('sysctl -qw net.ipv4.ip_forward=1')
        r.run(f'nft add table ip t && nft add chain ip t behind {{ type nat hook postrouting priority 100 \\; }} && nft add rule ip t behind oifname wan masquerade {"random,fully-random" if strict else ""}')
        r.run('nft add chain ip t through { type filter hook forward priority 0 \\; } && nft add rule ip t through iifname wan ct state new drop'); r.run('nft add chain ip t inside { type filter hook input priority 0 \\; } && nft add rule ip t inside iifname wan ct state new drop')
        if upnp:
            r.run('nft add chain ip t dn { type nat hook prerouting priority -100 \\; } && nft add chain ip t letin && nft insert rule ip t through jump letin'); q = subprocess.Popen(['ip', 'netns', 'exec', r.name, sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'fake_igd.py'), '192.168.1.1', outside or f'203.0.113.{k[0]}', upnp], stdout=subprocess.PIPE, text=True); other.append(q); igd[n] = l = []; threading.Thread(target=lambda: [l.append(x.strip()) for x in q.stdout], daemon=True).start()
        out = []
        for i in range(pcs): b = Box(f'c{n}{i}'); sw.plug(b, f'192.168.1.{2 + i}', 'eth0'); b.run('ip route add default via 192.168.1.1'); out.append(b)
        return out
    g_, h_ = home(6, strict=True, pcs=2); a_, = home(1); b_, = home(2); c_, = home(3, strict=True); d_, = home(4, strict=True); e_, f_ = home(5, pcs=2)
    u_, = home(7, strict=True, upnp='yes'); v_, = home(8, strict=True, upnp='permanent'); w_, = home(9, upnp='yes', outside='100.64.0.9') # the last one: behind a second router of the provider
    def case(boxes, title, want):
        a = [Player(b, f'P{i}{title[:1]}{len(players)}', at) for i, b in enumerate(boxes)]; gather(a, title); w = flows(a, title + ': everything arrives', 5); g = ways(a, w); print('      way:', ', '.join(f'{i}->{j} {x}' for (i, j), x in g.items())); want and ok(all(x == want for x in g.values()), f'{title}: {want}', g); return a
    x = case([a_, b_], 'Two homes', 'direct'); x[0].say('crash'); ok(x[1].wait('host 1 players 1 ', 25), 'Two homes: the host crashes, the other one stays', x[1].state()); finish(x)
    finish(case([e_, f_], 'Two PCs in one home', 'direct')); finish(case([g_, h_], 'One home, strict router', 'direct'))
    x = case([u_, c_], 'UPnP and a strict router', 'direct'); finish(x); time.sleep(2); ok(any(y.startswith('OPEN') for y in igd[7]) and igd[7][-1].startswith('CLOSED'), 'the port is closed again afterwards', igd[7])
    finish(case([v_, d_], 'UPnP without a time limit', 'direct')); finish(case([w_, a_], 'UPnP behind a second router', 'direct'))
    x = case([a_, c_, d_, u_], 'Strict routers, a third one helps', None); print('     ', [q.play() for q in x]); finish(x)
    x = case([a_, b_, c_, d_, e_, u_], 'All six', None); t = time.time(); x[5].say('leave'); time.sleep(6); finish(x)
    y = [Player(b, f'Zed{i}', at) for i, b in enumerate([c_, d_])]; gather(y, 'Two strict routers alone'); time.sleep(4); print('      nobody can help them:', [q.play() for q in y]); finish(y)
def athome():
    """The server runs on one of the players' PCs at home, as in our first tests. Another player in the same home, the rest outside."""
    net = Switch('i'); k = [10]
    def home(n, strict=False, pcs=1, upnp=False):
        k[0] += 1; r = Box(f'r{n}'); net.plug(r, f'203.0.113.{k[0]}', 'wan'); sw = Switch(f'h{n}'); sw.plug(r, '192.168.1.1', 'lan'); r.run('sysctl -qw net.ipv4.ip_forward=1'); r.run('ip route add default via 203.0.113.1')
        r.run(f'nft add table ip t && nft add chain ip t behind {{ type nat hook postrouting priority 100 \\; }} && nft add rule ip t behind oifname wan masquerade {"random,fully-random" if strict else ""}')
        r.run('nft add chain ip t through { type filter hook forward priority 0 \\; } && nft add rule ip t through iifname wan ct state new drop'); r.run('nft add chain ip t inside { type filter hook input priority 0 \\; } && nft add rule ip t inside iifname wan ct state new drop')
        if upnp: r.run('nft add chain ip t dn { type nat hook prerouting priority -100 \\; } && nft add chain ip t letin && nft insert rule ip t through jump letin'); q = subprocess.Popen(['ip', 'netns', 'exec', r.name, sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'fake_igd.py'), '192.168.1.1', f'203.0.113.{k[0]}'], stdout=subprocess.PIPE, text=True); other.append(q); l = []; threading.Thread(target=lambda: [l.append(x.strip()) for x in q.stdout], daemon=True).start()
        out = []
        for i in range(pcs): b = Box(f'c{n}{i}'); sw.plug(b, f'192.168.1.{2 + i}', 'eth0'); b.run('ip route add default via 192.168.1.1'); out.append(b)
        e = time.time() + 20
        while upnp and 'READY' not in l and time.time() < e: time.sleep(.05)
        return (out, l) if upnp else out
    (ark, sofa), igd = home(1, pcs=2, upnp=True); easy, = home(2); hard, = home(3, strict=True); far, = home(4)
    d = tempfile.mkdtemp(); json.dump({'port': 7780, 'home': True, 'data': d + '/data', 'requests_per_second': 1000, 'names_per_hour': 1000}, open(d + '/config.json', 'w'))
    s = subprocess.Popen(['ip', 'netns', 'exec', ark.name, SERVER, '-home-without-login', '-config', d + '/config.json'], cwd=d, stderr=open(d + '/log', 'w')); other.append(s); e = time.time() + 20
    while time.time() < e and 'launchers of the others' not in open(d + '/log').read(): time.sleep(.1)
    log = open(d + '/log').read(); ok('203.0.113.11:7780#' in log and '127.0.0.1:7780#' in log, 'Server at home: it opens its port and says both lines', log); print_ = re.search('#([0-9a-f]{64})', log)[1]
    def case(who, title):
        a = [Player(b, f'P{i}H{len(players)}', at + ':7780#' + print_) for i, (b, at) in enumerate(who)]; gather(a, title); w = flows(a, title + ': everything arrives', 5); print('      way:', ', '.join(f'{i}->{j} {x}' for (i, j), x in ways(a, w).items())); return a, ways(a, w)
    me, out = (ark, '127.0.0.1'), '203.0.113.11'
    a, w = case([me, (easy, out)], 'At home, one outside'); ok(all(x == 'direct' for x in w.values()), 'At home, one outside: direct', w); finish(a)
    a, w = case([(easy, out), (hard, out), me], 'At home, strict ones outside'); ok(w[(1, 2)] == w[(2, 1)] == w[(0, 2)] == 'direct', 'At home, strict ones outside: the one at the server is reached by all', w); finish(a)
    a, w = case([me, (sofa, '192.168.1.2'), (easy, out), (hard, out), (far, out)], 'At home, five players'); ok(w[(0, 1)] == w[(1, 0)] == 'direct', 'At home, five players: the two in one home straight to each other', w); finish(a)
    s.terminate(); s.wait(8); time.sleep(.5); ok(any('CLOSED 7780 TCP' == x for x in igd) and any('CLOSED 7780 UDP' == x for x in igd), 'Server at home: the port is closed again when it ends', igd)
try: only in ('', 'lan') and lan(); only in ('', 'internet') and internet(); only in ('', 'home') and athome(); ok(all('Sanitizer' not in ' '.join(p.l) and 'runtime error' not in ' '.join(p.l) for p in players), 'no memory error')
finally:
    [p.p.kill() for p in players if p.p.poll() is None]; [p.kill() for p in other]; time.sleep(.3); [sh(f'ip netns del {n}', False) for n in spaces]
print('net:', bad, 'failed'); sys.exit(bad > 0)
