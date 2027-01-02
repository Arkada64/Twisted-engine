"""A home router's UPnP, for test_net.py: runs inside the router's own network space and opens ports with nft.  fake_igd.py <address inside> <address outside> [permanent]"""
import http.server, re, socket, struct, subprocess, sys, threading
IN, OUT = sys.argv[1:3]; PERMANENT = 'permanent' in sys.argv; open_ = {}
def nft(c): subprocess.run(['nft'] + c.split(' '), check=True)
def rules():
    nft('flush chain ip t dn'); nft('flush chain ip t letin')
    for (port, kind), (ip, inner) in open_.items(): nft(f'add rule ip t dn iifname wan {kind} dport {port} dnat to {ip}:{inner}'); nft(f'add rule ip t letin iifname wan ip daddr {ip} {kind} dport {inner} accept')
class H(http.server.BaseHTTPRequestHandler):
    def log_message(s, *a): pass
    def out(s, c, b): s.send_response(c); s.send_header('Content-Length', str(len(b))); s.end_headers(); s.wfile.write(b.encode())
    def do_GET(s): s.out(200, '<?xml version="1.0"?><root><device><deviceType>urn:schemas-upnp-org:device:InternetGatewayDevice:1</deviceType><serviceList><service><serviceType>urn:schemas-upnp-org:service:Layer3Forwarding:1</serviceType><controlURL>/wrong</controlURL></service></serviceList><deviceList><device><serviceList><service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType><serviceId>x</serviceId><controlURL>/ctl/IPConn</controlURL></service></serviceList></device></deviceList></device></root>')
    def do_POST(s):
        b = s.rfile.read(int(s.headers['Content-Length'])).decode(); a = s.headers['SOAPAction'].strip('"').split('#')[1]; g = lambda n: re.search(f'<{n}>(.*?)</{n}>', b)[1]
        def fail(n): s.out(500, f'<s:Envelope><s:Body><s:Fault><detail><UPnPError><errorCode>{n}</errorCode></UPnPError></detail></s:Fault></s:Body></s:Envelope>')
        if s.path != '/ctl/IPConn': return fail(401)
        if a == 'AddPortMapping':
            port, who = (int(g('NewExternalPort')), g('NewProtocol').lower()), (g('NewInternalClient'), int(g('NewInternalPort')))
            if who[0] != s.client_address[0]: return fail(606)
            if PERMANENT and g('NewLeaseDuration') != '0': return fail(725)
            if open_.get(port, who) != who: return fail(718)
            open_[port] = who; rules(); print('OPEN', *port, *who, flush=True)
        elif a == 'DeletePortMapping': open_.pop((int(g('NewExternalPort')), g('NewProtocol').lower()), None); rules(); print('CLOSED', g('NewExternalPort'), g('NewProtocol'), flush=True)
        s.out(200, f'<s:Envelope xmlns:s="x"><s:Body><u:{a}Response xmlns:u="y">' + (f'<NewExternalIPAddress>{OUT}</NewExternalIPAddress>' if a == 'GetExternalIPAddress' else '') + f'</u:{a}Response></s:Body></s:Envelope>')
threading.Thread(target=http.server.ThreadingHTTPServer((IN, 5000), H).serve_forever, daemon=True).start()
u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); u.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); u.bind(('', 1900))
u.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, socket.inet_aton('239.255.255.250') + socket.inet_aton(IN)); print('READY', flush=True)
while True:
    b, a = u.recvfrom(2048)
    if b'M-SEARCH' in b and b'InternetGatewayDevice:1' in b: u.sendto(f'HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=120\r\nST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\nLocation: http://{IN}:5000/desc.xml\r\n\r\n'.encode(), a)
