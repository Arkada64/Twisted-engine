#include "lobby.h"
#include "json.h"

#include <chrono>

namespace tw::net
{
    struct AnswerJson { int status = 0; Json json; std::string code, message; };

    namespace
    {
        int digit(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
        template <size_t N> bool unhex(const std::string &s, std::array<uint8_t, N> &out)
        {
            if (s.size() != 2 * N) return false;
            for (size_t i = 0; i < N; ++i) { const int a = digit(s[2 * i]), b = digit(s[2 * i + 1]); if (a < 0 || b < 0) return false; out[i] = static_cast<uint8_t>(a * 16 + b); }
            return true;
        }
        AnswerJson understand(const Answer &a)
        {
            AnswerJson r{a.status, {}, "", a.error};
            if (!a.status) return r;
            if (!Json::parse(a.body, r.json)) { r.status = 0, r.message = "The server's answer makes no sense."; return r; }
            if (a.status >= 400) r.code = r.json["error"]["code"].words(40), r.message = r.json["error"]["message"].words(300);
            return r;
        }
    }

    Setup readSetup(const Json &j)
    {
        Setup s{j["title"].words(160), j["mode"].words(32), j["map"].words(32), static_cast<int>(j["max_players"].whole(2, 8, 8)), j["late_join"].yes(), {}};
        for (const auto &[k, v] : j["options"].object) if (s.options.size() < 32) s.options[k.substr(0, 32)] = v.words(64);
        return s;
    }
    std::string writeSetup(const Setup &s)
    {
        std::string o = "{\"title\":" + Json::quote(s.title) + ",\"mode\":" + Json::quote(s.mode) + ",\"map\":" + Json::quote(s.map) + ",\"max_players\":" + std::to_string(s.players) +
                        ",\"late_join\":" + (s.lateJoin ? "true" : "false") + ",\"options\":{";
        for (const auto &[k, v] : s.options) o += (o.back() == '{' ? "" : ",") + Json::quote(k) + ":" + Json::quote(v);
        return o + "}}";
    }

    bool ServerAddress::parse(const std::string &s, ServerAddress &out)
    {
        const size_t hash = s.find('#'), colon = s.rfind(':', hash);
        if (hash == std::string::npos || colon == std::string::npos || !colon || colon > 253 || hash - colon - 1 > 5) return false;
        int port = 0;
        for (size_t i = colon + 1; i < hash; ++i) { if (s[i] < '0' || s[i] > '9') return false; port = port * 10 + (s[i] - '0'); }
        for (size_t i = 0; i < colon; ++i) if (!std::isalnum(static_cast<unsigned char>(s[i])) && s[i] != '.' && s[i] != '-') return false;
        out.host = s.substr(0, colon), out.port = static_cast<uint16_t>(port);
        return port > 0 && port < 65536 && unhex(s.substr(hash + 1), out.certificate);
    }

    Lobby::Lobby(ServerAddress server, std::string build) : server_(server), build_(std::move(build)), https_(server), worker_([this] { work(); }) {}
    Lobby::~Lobby()
    {
        { std::lock_guard lock(m_); stop_ = true, jobs_.clear(); if (watcher_) watcher_->cancel(); }
        wake_.notify_all();
        worker_.join();
        if (watching_.joinable()) watching_.join();
        link_.close();
        if (!token_.empty()) https_.call("POST", "/v1/logout", token_, "{}", 1500);
    }
    void Lobby::add(Job j) { { std::lock_guard lock(m_); if (jobs_.size() < 64) jobs_.push_back(std::move(j)); state_.busy = true; } wake_.notify_all(); }
    void Lobby::work()
    {
        for (;;)
        {
            Job j;
            {
                std::unique_lock lock(m_);
                state_.busy = !jobs_.empty();
                wake_.wait(lock, [&] { return stop_ || !jobs_.empty(); });
                if (stop_) return;
                j = std::move(jobs_.front()), jobs_.pop_front();
            }
            j();
        }
    }
    Lobby::State Lobby::state() const { std::lock_guard lock(m_); return state_; }
    void Lobby::clearNotice() { std::lock_guard lock(m_); state_.notice.clear(); }

    bool Lobby::ask(const char *method, const std::string &path, const std::string &body, AnswerJson &out)
    {
        out = understand(https_.call(method, path, token_, body, 10000));
        if (out.status >= 200 && out.status < 300) return true;
        std::lock_guard lock(m_);
        state_.notice = out.message;
        if (!out.status || out.code == "login_needed") state_.where = Where::Offline, state_.list.clear();
        return false;
    }

    void Lobby::connect(const std::string &name)
    {
        add([this, name]
        {
            { std::lock_guard lock(m_); if (state_.where != Where::Offline) return; state_.where = Where::Connecting, state_.notice.clear(); }
            token_.clear();
            AnswerJson a;
            if (!ask("POST", "/v1/hello", "{\"name\":" + Json::quote(name) + "}", a)) { std::lock_guard lock(m_); state_.where = Where::Offline; return; }
            token_ = a.json["token"].words(200);
            std::lock_guard lock(m_);
            state_.name = a.json["name"].words(24);
            state_.where = token_.empty() || state_.name.empty() ? Where::Offline : Where::Online;
        });
        refresh();
    }
    void Lobby::refresh()
    {
        add([this]
        {
            { std::lock_guard lock(m_); if (state_.where != Where::Online) return; }
            AnswerJson a;
            if (!ask("GET", "/v1/matches", "", a)) return;
            std::vector<Listed> list;
            for (const Json &j : a.json["matches"].list)
                if (const uint32_t id = static_cast<uint32_t>(j["id"].whole(1, 0xFFFFFFFFll, 0)); id && list.size() < 500)
                    list.push_back({id, readSetup(j["setup"]), j["host"].words(24), static_cast<int>(j["players"].whole(0, 8, 0)), j["state"].text == "playing", j["locked"].yes(), j["build"].text == build_});
            std::lock_guard lock(m_);
            state_.list = std::move(list);
        });
    }
    void Lobby::create(const Setup &s, const std::string &password)
    {
        add([this, s, password]
        {
            AnswerJson a;
            if (ask("POST", "/v1/matches", "{\"setup\":" + writeSetup(s) + ",\"build\":" + Json::quote(build_) + ",\"password\":" + Json::quote(password) + ",\"direct\":true}", a)) enter(a.json);
        });
    }
    void Lobby::join(uint32_t id, const std::string &password)
    {
        add([this, id, password]
        {
            AnswerJson a;
            if (ask("POST", "/v1/matches/" + std::to_string(id) + "/join", "{\"build\":" + Json::quote(build_) + ",\"password\":" + Json::quote(password) + ",\"direct\":true}", a)) enter(a.json);
        });
    }
    void Lobby::post(const std::string &what, const std::string &body)
    {
        add([this, what, body]
        {
            uint32_t id;
            { std::lock_guard lock(m_); if (state_.where != Where::InMatch) return; id = state_.match.id; }
            AnswerJson a;
            ask("POST", "/v1/matches/" + std::to_string(id) + "/" + what, body, a);
        });
    }
    void Lobby::ready(bool on) { post("ready", on ? "{\"ready\":true}" : "{\"ready\":false}"); }
    void Lobby::setup(const Setup &s) { post("setup", "{\"setup\":" + writeSetup(s) + "}"); }
    void Lobby::start() { post("start", "{}"); }
    void Lobby::stop() { post("stop", "{}"); }
    void Lobby::kick(const std::string &name) { post("kick", "{\"name\":" + Json::quote(name) + "}"); }
    void Lobby::leave() { post("leave", "{}"); add([this] { out(""); }); refresh(); }

    void Lobby::enter(const Json &ticket)
    {
        out("");
        Ticket t;
        t.match = static_cast<uint32_t>(ticket["match"]["id"].whole(1, 0xFFFFFFFFll, 0));
        t.slot = static_cast<int>(ticket["slot"].whole(0, kMaxPlayers - 1, -1));
        std::string error = "The server's answer makes no sense.";
        const auto port = static_cast<uint16_t>(ticket["relay_port"].whole(0, 65535, 0));
        if (port) t.relay = Endpoint::find(server_.host, port);
        Link::Handler h;
        h.receive = [this](int slot, const uint8_t *d, size_t n) { if (receive) receive(slot, d, n); };
        if (!t.match || t.slot < 0 || !unhex(ticket["relay_key"].text, t.relayKey) || !unhex(ticket["match_key"].text, t.matchKey) || !link_.open(t, 0, h, error))
        {
            https_.call("POST", "/v1/matches/" + std::to_string(t.match) + "/leave", token_, "{}", 5000);
            std::lock_guard lock(m_);
            state_.notice = error;
            return;
        }
        std::lock_guard lock(m_);
        state_.where = Where::InMatch, state_.match = {}, state_.match.id = t.match, state_.match.slot = t.slot;
        take(ticket["match"]);
        watcher_ = std::make_unique<Https>(server_);
        watching_ = std::thread([this, id = t.match, token = token_, v = state_.match.version] { watch(id, token, v); });
    }
    // Holding m_.
    void Lobby::take(const Json &j)
    {
        Joined &m = state_.match;
        m.setup = readSetup(j["setup"]), m.playing = j["state"].text == "playing";
        m.host = static_cast<int>(j["host"].whole(0, kMaxPlayers - 1, 0)), m.version = static_cast<int>(j["version"].whole(0, 1ll << 30, 0));
        m.members.clear();
        std::map<int, Endpoint> now;
        for (const Json &p : j["players"].list)
        {
            const int slot = static_cast<int>(p["slot"].whole(0, kMaxPlayers - 1, -1));
            if (slot < 0 || m.members.size() >= kMaxPlayers) continue;
            m.members.push_back({p["name"].words(24), slot, p["ready"].yes(), Endpoint::parse(p["address"].text)});
            if (slot != m.slot) now[slot] = m.members.back().address;
        }
        for (const auto &[slot, a] : linked_) if (!now.count(slot)) link_.removePlayer(slot);
        for (const auto &[slot, a] : now) if (const auto i = linked_.find(slot); i == linked_.end() || !(i->second == a)) link_.setPlayer(slot, a);
        linked_ = std::move(now);
    }
    void Lobby::watch(uint32_t id, std::string token, int version)
    {
        for (int failed = 0;;)
        {
            const AnswerJson a = understand(watcher_->call("GET", "/v1/matches/" + std::to_string(id) + "?since=" + std::to_string(version), token, "", 40000));
            std::unique_lock lock(m_);
            if (stop_ || state_.where != Where::InMatch || state_.match.id != id) return;
            if (a.status == 200) { failed = 0, take(a.json["match"]), version = state_.match.version; continue; }
            if (a.code == "not_found" || a.code == "not_in_match" || a.code == "login_needed" || ++failed > 8)
            {
                const std::string why = a.code == "not_found" ? "The match is over." : a.code == "not_in_match" ? "You are not in the match any more." : "The connection to the server is lost.";
                state_.where = a.code.empty() || a.code == "login_needed" ? Where::Offline : Where::Online;
                state_.notice = why;
                return; // the link is closed by out() before the next match, or by leave()
            }
            wake_.wait_for(lock, std::chrono::milliseconds(300 * failed), [&] { return stop_; }); // a short break: the others play on
        }
    }
    // On the worker: out of the match, everything closed.
    void Lobby::out(const std::string &notice)
    {
        {
            std::lock_guard lock(m_);
            if (state_.where == Where::InMatch) state_.where = Where::Online;
            state_.match = {};
            if (!notice.empty()) state_.notice = notice;
            if (watcher_) watcher_->cancel();
        }
        if (watching_.joinable()) watching_.join();
        link_.close();
        std::lock_guard lock(m_);
        watcher_.reset(), linked_.clear();
    }
}
