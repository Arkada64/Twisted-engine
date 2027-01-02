// The launcher without its window, for test_login.py: login_pc <host:port#certificate> <file for the kept log-in>   commands: start | cancel | retry | pass | logout | quit
#include "../login.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
using namespace tw::net;
int main(int n, char **a)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (n < 3) return 2;
    Login::Options o;
    if (!ServerAddress::parse(a[1], o.server)) return 2;
    const std::string file = a[2];
    { std::ifstream f(file); o.kept.assign(std::istreambuf_iterator<char>(f), {}); }
    o.keep = [&](const std::string &s) { std::ofstream(file) << s; };
    o.browser = [](const std::string &u) { std::printf("URL %s\n", u.c_str()); };
    o.waitSeconds = 8;
    {
    Login l(o);
    static std::mutex m; static std::deque<std::string> q;
    std::thread([] { for (std::string s; std::getline(std::cin, s);) { std::lock_guard g(m); q.push_back(s); } std::lock_guard g(m); q.push_back("quit"); }).detach();
    for (std::string said;;)
    {
        std::string c; { std::lock_guard g(m); if (!q.empty()) c = q.front(), q.pop_front(); }
        if (c == "start") l.start(); else if (c == "cancel") l.cancel(); else if (c == "retry") l.retry(); else if (c == "pass") l.askPass(); else if (c == "logout") l.logout(); else if (c == "quit") break;
        const Login::State s = l.state();
        static const char *const w[] = {"checking", "offline", "out", "browser", "in"};
        const std::string now = std::string(w[int(s.where)]) + " " + s.name + " | " + s.notice + " | " + s.invite + " | " + s.news;
        if (now != said) std::printf("STATE %s\n", (said = now).c_str());
        if (std::string p; l.takePass(p)) std::printf("PASS %s\n", p.c_str());
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    }
    std::_Exit(0); // the thread above still reads
}
