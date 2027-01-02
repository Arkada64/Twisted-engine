// Asks the home's router (UPnP) to let the other players in on our UDP port while a match runs, and takes it back afterwards. Works on a thread
// of its own; without such a router nothing happens. The router's answers are checked like a stranger's: only from our own network, and short.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace tw::net
{
    class Upnp
    {
    public:
        // inside: our own address in the home's network. opened: the router's address outside and the port there; 0, 0: it is over. On the thread.
        Upnp(uint32_t inside, uint16_t port, std::function<void(uint32_t ip, uint16_t port)> opened);
        ~Upnp(); // closes the port again, two seconds at most
    private:
        struct Router { uint32_t ip = 0; uint16_t port = 0; std::string path, service; };
        void work();
        bool find(Router &r);
        std::string http(const Router &r, const std::string &head, const std::string &body, int ms);
        std::string ask(const Router &r, const char *action, const std::string &fields, int ms = 3000); // the whole answer, empty: none
        bool sleep(int ms); // false: it is time to go
        const uint32_t inside_;
        const uint16_t port_;
        const std::function<void(uint32_t, uint16_t)> opened_;
        std::mutex m_;
        std::condition_variable wake_;
        std::atomic<bool> stop_{false};
        std::thread thread_;
    };
    bool homeNetwork(uint32_t ip); // 10/8, 172.16/12, 192.168/16
}
