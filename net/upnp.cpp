#include "upnp.h"
#include "link.h"

#include <algorithm>
#include <cctype>
#include <chrono>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using socklen = int;
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
using socklen = socklen_t;
#endif

namespace tw::net
{
    namespace
    {
#ifdef _WIN32
        using Sock = SOCKET;
        constexpr Sock kNone = INVALID_SOCKET;
        void shut(Sock s) { closesocket(s); }
        void nowait(Sock s) { u_long on = 1; ioctlsocket(s, FIONBIO, &on); }
        int ready(Sock s, bool write, int ms) { WSAPOLLFD p{s, static_cast<SHORT>(write ? POLLWRNORM : POLLRDNORM), 0}; return WSAPoll(&p, 1, ms); }
#else
        using Sock = int;
        constexpr Sock kNone = -1;
        void shut(Sock s) { ::close(s); }
        void nowait(Sock s) { fcntl(s, F_SETFL, O_NONBLOCK); }
        int ready(Sock s, bool write, int ms) { pollfd p{s, static_cast<short>(write ? POLLOUT : POLLIN), 0}; return poll(&p, 1, ms); }
#endif
        constexpr size_t kMost = 128 * 1024; // of one answer
        constexpr int kLease = 3600;         // s: after a crash the router forgets us by itself

        sockaddr_in at(uint32_t ip, uint16_t port) { sockaddr_in a{}; a.sin_family = AF_INET, a.sin_port = htons(port), a.sin_addr.s_addr = htonl(ip); return a; }
        std::string dotted(uint32_t ip) { const std::string s = Endpoint{ip, 1}.text(); return s.substr(0, s.find(':')); }
        std::string lower(std::string s) { for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return s; }
        // The text between <name> and </name> from `from` on; the name may have a prefix (u:...). Nothing else of XML is needed, and nothing else is read.
        std::string between(const std::string &x, const std::string &name, size_t from = 0, size_t *end = nullptr)
        {
            for (size_t i = from; (i = x.find(name + ">", i)) != std::string::npos; ++i)
            {
                const size_t open = x.rfind('<', i);
                if (!i || open == std::string::npos || i - open > 20 || x[open + 1] == '/' || (open + 1 != i && x[i - 1] != ':')) continue;
                const size_t a = i + name.size() + 1, b = x.find("</", a);
                if (b == std::string::npos) return {};
                if (end) *end = b;
                return x.substr(a, std::min<size_t>(b - a, 300));
            }
            return {};
        }
        // http://<address>:<port>/<path>; only a plain address of our own network, and only signs that belong in one.
        bool place(const std::string &url, uint32_t &ip, uint16_t &port, std::string &path)
        {
            if (lower(url.substr(0, 7)) != "http://" || url.size() > 300) return false;
            const size_t slash = url.find('/', 7);
            std::string host = url.substr(7, slash == std::string::npos ? std::string::npos : slash - 7);
            if (host.find(':') == std::string::npos) host += ":80";
            const Endpoint e = Endpoint::parse(host);
            path = slash == std::string::npos ? "/" : url.substr(slash);
            if (!e.valid() || !homeNetwork(e.ip)) return false;
            for (const char c : path) if (static_cast<unsigned char>(c) <= 32 || static_cast<unsigned char>(c) > 126) return false;
            ip = e.ip, port = e.port;
            return true;
        }
    }

    bool homeNetwork(uint32_t ip) { return ip >> 24 == 10 || ip >> 20 == 0xAC1 || ip >> 16 == 0xC0A8; }

    Upnp::Upnp(uint32_t inside, uint16_t port, std::function<void(uint32_t, uint16_t)> opened) : inside_(inside), port_(port), opened_(std::move(opened))
    {
        if (homeNetwork(inside_) && port_) thread_ = std::thread([this] { work(); });
    }
    Upnp::~Upnp()
    {
        { std::lock_guard l(m_); stop_ = true; }
        wake_.notify_all();
        if (thread_.joinable()) thread_.join();
    }
    bool Upnp::sleep(int ms)
    {
        std::unique_lock l(m_);
        return !wake_.wait_for(l, std::chrono::milliseconds(ms), [this] { return stop_.load(); });
    }

    std::string Upnp::http(const Router &r, const std::string &head, const std::string &body, int ms)
    {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        const auto left = [&] { return static_cast<int>(std::max<long long>(0, std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now()).count())); };
        const Sock s = socket(AF_INET, SOCK_STREAM, 0);
        if (s == kNone) return {};
        nowait(s);
        const sockaddr_in me = at(inside_, 0), to = at(r.ip, r.port);
        bind(s, reinterpret_cast<const sockaddr *>(&me), sizeof me);
        connect(s, reinterpret_cast<const sockaddr *>(&to), sizeof to);
        std::string in, q = head + "Host: " + dotted(r.ip) + ":" + std::to_string(r.port) + "\r\nConnection: close\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
        bool good = true;
        for (size_t done = 0; good && done < q.size();)
        {
            if (ready(s, true, left()) <= 0) { good = false; break; }
#ifdef _WIN32
            const auto n = ::send(s, q.data() + done, static_cast<int>(q.size() - done), 0);
#else
            const auto n = ::send(s, q.data() + done, q.size() - done, MSG_NOSIGNAL);
#endif
            if (n <= 0) good = false; else done += static_cast<size_t>(n);
        }
        for (char b[4096]; good && in.size() < kMost && ready(s, false, left()) > 0;)
        {
            const auto n = recv(s, b, sizeof b, 0);
            if (n <= 0) break;
            in.append(b, static_cast<size_t>(n));
            if (in.find("</s:Envelope>") != std::string::npos || in.find("</root>") != std::string::npos) break; // some routers never hang up
        }
        shut(s);
        return in.rfind("HTTP/1.", 0) == 0 ? in : std::string();
    }

    bool Upnp::find(Router &r)
    {
        const Sock s = socket(AF_INET, SOCK_DGRAM, 0);
        if (s == kNone) return false;
        nowait(s);
        const sockaddr_in me = at(inside_, 0), all = at(0xEFFFFFFA, 1900);
        const in_addr card{me.sin_addr};
        setsockopt(s, IPPROTO_IP, IP_MULTICAST_IF, reinterpret_cast<const char *>(&card), sizeof card);
        bool found = false;
        if (!bind(s, reinterpret_cast<const sockaddr *>(&me), sizeof me))
            for (int go = 0; go < 3 && !found && !stop_; ++go)
            {
                for (const char *what : {"urn:schemas-upnp-org:device:InternetGatewayDevice:1", "urn:schemas-upnp-org:device:InternetGatewayDevice:2"})
                {
                    const std::string q = std::string("M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 1\r\nST: ") + what + "\r\n\r\n";
                    sendto(s, q.data(), static_cast<int>(q.size()), 0, reinterpret_cast<const sockaddr *>(&all), sizeof all);
                }
                const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
                for (int answers = 0; answers < 16 && !found && !stop_ && std::chrono::steady_clock::now() < end;)
                {
                    if (ready(s, false, 100) <= 0) continue;
                    char b[2048];
                    sockaddr_in from{};
                    socklen fn = sizeof from;
                    const auto n = recvfrom(s, b, sizeof b, 0, reinterpret_cast<sockaddr *>(&from), &fn);
                    if (n <= 0) continue;
                    ++answers;
                    const std::string a(b, static_cast<size_t>(n)), l = lower(a);
                    size_t i = l.find("\r\nlocation:");
                    if (i == std::string::npos || l.find("internetgatewaydevice") == std::string::npos) continue;
                    i = a.find_first_not_of(" \t", i + 11);
                    if (i == std::string::npos) continue;
                    Router x;
                    // The address in the answer has to be the one that answered: nobody sends us to another machine.
                    if (!place(a.substr(i, a.find("\r\n", i) - i), x.ip, x.port, x.path) || x.ip != ntohl(from.sin_addr.s_addr)) continue;
                    const std::string about = http(x, "GET " + x.path + " HTTP/1.1\r\n", "", 3000);
                    for (size_t at_ = 0, e = 0; !found && !(x.service = between(about, "serviceType", at_, &e)).empty(); at_ = e)
                    {
                        if (x.service != "urn:schemas-upnp-org:service:WANIPConnection:1" && x.service != "urn:schemas-upnp-org:service:WANIPConnection:2" && x.service != "urn:schemas-upnp-org:service:WANPPPConnection:1") continue;
                        std::string control = between(about, "controlURL", e);
                        uint32_t ip = x.ip;
                        uint16_t port = x.port;
                        std::string path = control;
                        if (control.find("://") != std::string::npos) { if (!place(control, ip, port, path)) continue; }
                        else if (control.empty() || !std::all_of(control.begin(), control.end(), [](char c) { return static_cast<unsigned char>(c) > 32 && static_cast<unsigned char>(c) < 127; })) continue;
                        else if (control[0] != '/') path = "/" + control;
                        if (ip != x.ip) continue;
                        x.port = port, x.path = path, r = x, found = true;
                    }
                }
            }
        shut(s);
        return found;
    }

    std::string Upnp::ask(const Router &r, const char *action, const std::string &fields, int ms)
    {
        const std::string body = std::string("<?xml version=\"1.0\"?>\r\n<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:") +
                                 action + " xmlns:u=\"" + r.service + "\">" + fields + "</u:" + action + "></s:Body></s:Envelope>\r\n";
        return http(r, "POST " + r.path + " HTTP/1.1\r\nContent-Type: text/xml; charset=\"utf-8\"\r\nSOAPAction: \"" + r.service + "#" + action + "\"\r\n", body, ms);
    }

    void Upnp::work()
    {
        Router r;
        if (!find(r)) return;
        const auto good = [](const std::string &a) { const size_t s = a.find(' '); return s != std::string::npos && a.compare(s + 1, 3, "200") == 0; };
        const Endpoint out = Endpoint::parse(between(ask(r, "GetExternalIPAddress", ""), "NewExternalIPAddress") + ":1");
        uint16_t port = port_;
        int lease = kLease;
        const auto open = [&]
        {
            return ask(r, "AddPortMapping", "<NewRemoteHost></NewRemoteHost><NewExternalPort>" + std::to_string(port) + "</NewExternalPort><NewProtocol>UDP</NewProtocol><NewInternalPort>" + std::to_string(port_) +
                       "</NewInternalPort><NewInternalClient>" + dotted(inside_) + "</NewInternalClient><NewEnabled>1</NewEnabled><NewPortMappingDescription>Twisted Engine</NewPortMappingDescription><NewLeaseDuration>" +
                       std::to_string(lease) + "</NewLeaseDuration>");
        };
        bool there = false;
        for (int i = 0; i < 6 && !there && !stop_; ++i)
        {
            const std::string a = open();
            if ((there = good(a))) break;
            const std::string why = between(a, "errorCode");
            if (why == "725" && lease) lease = 0;                                       // it knows no time limit
            else if (why == "718") port = static_cast<uint16_t>(20000 + (port * 31u + 7919u) % 40000); // somebody else has it
            else if (why == "402" && lease) lease = 0;
            else break;
        }
        if (!there) return;
        if (out.valid() && opened_) opened_(out.ip, port);
        while (sleep(lease ? lease * 500 : 1800 * 1000)) open(); // again at half time
        ask(r, "DeletePortMapping", "<NewRemoteHost></NewRemoteHost><NewExternalPort>" + std::to_string(port) + "</NewExternalPort><NewProtocol>UDP</NewProtocol>", 2000);
    }
}
