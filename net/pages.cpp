#include "pages.h"

#include <algorithm>
#include <cstdlib>
#include <tuple>

namespace tw::net
{
    Desk Desk::of(Lobby &l, std::string name)
    {
        return {[&l] { return l.state(); }, [&l, name] { l.connect(name); }, [&l] { l.refresh(); }, [&l] { l.leave(); }, [&l] { l.start(); }, [&l] { l.clearNotice(); },
                [&l](const Setup &s, const std::string &p) { l.create(s, p); }, [&l](uint32_t id, const std::string &p) { l.join(id, p); }, [&l](bool on) { l.ready(on); },
                [&l](const Setup &s) { l.setup(s); }, [&l](const std::string &n) { l.kick(n); }};
    }

    const std::vector<Choice> &scorings()
    {
        static const std::vector<Choice> all{{"kills", "KILLS ONLY"}, {"dogeatdog", "DOG EAT DOG"}, {"netkills", "NET KILLS"}, {"damage", "DAMAGE ONLY"}, {"netdamage", "NET DAMAGE"}, {"carnage", "CARNAGE"}};
        return all;
    }
    const std::vector<Choice> &balances()
    {
        static const std::vector<Choice> all{{"tmbo", "TMB ONLINE"}, {"tamed", "TAMED"}};
        return all;
    }
    namespace
    {
        bool byDamage(const std::string &scoring) { return scoring == "dogeatdog" || scoring == "damage" || scoring == "netdamage" || scoring == "carnage"; }
        // DM, LMS, ...: the list has little room, as in the original.
        std::string shortly(const std::string &mode)
        {
            if (mode == "DEATHMATCH") return "DM";
            std::string r;
            for (size_t i = 0; i < mode.size(); ++i) if (mode[i] != ' ' && (!i || mode[i - 1] == ' ')) r += mode[i];
            return r;
        }
        const char *explain(const std::string &s)
        {
            return s == "dogeatdog" ? "POINTS FOR KILLS AND ASSISTS, BY YOUR SHARE OF THE DAMAGE" : s == "netkills" ? "KILLS MINUS DEATHS" : s == "damage" ? "THE DAMAGE YOU DO" : s == "netdamage" ? "DAMAGE DONE MINUS DAMAGE TAKEN" :
                   s == "carnage" ? "DAMAGE, AND 30 FOR EACH KILL" : "KILLS MINUS SUICIDES";
        }
    }

    Pages::Pages(Desk desk, Choices choices) : desk_(std::move(desk)), choices_(std::move(choices))
    {
        if (!choices_.modes.empty()) setup_.mode = choices_.modes[0].id;
        if (!choices_.maps.empty()) setup_.map = choices_.maps[0].id;
        if (!choices_.cars.empty()) car_ = choices_.cars[0].id;
        setup_.options = {{"scoring", "kills"}, {"kills", "10"}, {"minutes", "10"}, {"balance", "tmbo"}, {"bots", "2"}, {"traffic", "0"}};
    }

    std::string Pages::name(const std::vector<Choice> &c, const std::string &id) const
    {
        for (const Choice &i : c) if (i.id == id) return i.name;
        return id;
    }
    std::string Pages::option(const char *name) const { const auto i = setup_.options.find(name); return i == setup_.options.end() ? "" : i->second; }
    bool Pages::everybodyReady() const
    {
        for (const Member &m : now_.match.members) if (m.slot != now_.match.slot && !m.ready) return false;
        return true;
    }

    void Pages::open()
    {
        now_ = desk_.state();
        desk_.clearNotice();
        at_ = At::Connecting, focus_ = 0, sure_ = changing_ = false;
        if (now_.where == Lobby::Where::Offline) desk_.connect();
        else if (now_.where == Lobby::Where::Online) desk_.refresh();
        follow();
    }

    // The server has the last word on where we are: a kick, a lost connection, the host's start.
    void Pages::follow()
    {
        now_ = desk_.state();
        if (at_ == At::Closed) return;
        using W = Lobby::Where;
        switch (now_.where)
        {
        case W::Offline: case W::Connecting: go(At::Connecting); break;
        case W::Online: if (at_ == At::Connecting || at_ == At::Lobby || at_ == At::Playing || changing_) changing_ = false, go(At::List); break;
        case W::InMatch:
            if (now_.match.playing) changing_ = false, go(At::Playing);
            else if (changing_ && !now_.match.isHost()) changing_ = false, go(At::Lobby);
            else if (!changing_) go(At::Lobby);
            break;
        }
        const int n = static_cast<int>(items().size());
        focus_ = std::clamp(focus_, 0, std::max(0, n - 1));
    }

    std::vector<Pages::Item> Pages::items() const
    {
        std::vector<Item> r;
        switch (at_)
        {
        case At::Connecting: if (now_.where == Lobby::Where::Offline && !now_.busy) r.push_back({Item::Again}); break;
        case At::List: r = {{Item::NewMatch}, {Item::Refresh}}; for (const Listed &m : now_.list) r.push_back({Item::Match, m.id}); break;
        case At::Create:
            if (!changing_) { r = {{Item::Title}, {Item::Password}, {Item::Make}}; break; } // the rest is set in the lobby, as in the original
            r = {{Item::Mode}, {Item::Map}};
            if (setup_.mode == "deathmatch") r.push_back({Item::Scoring});
            if (setup_.mode != "deathmatch" || option("scoring") != "dogeatdog") r.push_back({Item::Kills}); // points only, as in the original
            if (setup_.mode == "deathmatch" && byDamage(option("scoring"))) r.push_back({Item::Points});
            r.insert(r.end(), {{Item::Minutes}, {Item::Players}, {Item::Bots}, {Item::Traffic}, {Item::Late}, {Item::Balance}, {Item::Make}});
            break;
        case At::Password: r = {{Item::Enter}}; break;
        case At::Lobby: if (now_.match.isHost()) r = {{Item::Start}, {Item::Map}, {Item::Setup}, {Item::Leave}}; else r = {{Item::Ready}, {Item::Leave}};
            if (!choices_.cars.empty()) r.insert(r.begin() + 1, {Item::Car});
            break;
        default: break;
        }
        return r;
    }

    void Pages::change(Item::What what, int by)
    {
        const auto turn = [by](const std::vector<Choice> &c, std::string &id)
        {
            if (c.empty()) return;
            int i = 0; const int n = static_cast<int>(c.size());
            while (i < n && c[i].id != id) ++i;
            id = c[i == n ? 0 : (i + by + n) % n].id;
        };
        if (what == Item::Mode) turn(choices_.modes, setup_.mode);
        else if (what == Item::Map && at_ == At::Lobby) { std::string m = now_.match.setup.map; turn(choices_.maps, m), lobbyMap(m); }
        else if (what == Item::Map) turn(choices_.maps, setup_.map);
        else if (what == Item::Balance) { std::string b = option("balance"); turn(balances(), b), setup_.options["balance"] = b; }
        else if (what == Item::Car) turn(choices_.cars, car_);
        else if (what == Item::Scoring) { std::string s = option("scoring"); turn(scorings(), s), setup_.options["scoring"] = s;
            if (s == "dogeatdog") setup_.options["kills"] = "0", setup_.options["points"] = "1000";
            else if (option("kills") == "0") setup_.options["kills"] = "10", setup_.options.erase("points");
            if (!byDamage(s)) setup_.options.erase("points");
        }
        else if (what == Item::Kills || what == Item::Points || what == Item::Minutes)
        {
            const char *const name = what == Item::Kills ? "kills" : what == Item::Points ? "points" : "minutes";
            const int step = what == Item::Points ? 250 : 5, most = what == Item::Kills ? 100 : what == Item::Points ? 10000 : 60;
            int v = std::atoi(option(name).c_str());
            v = v % step ? v / step * step + (by > 0 ? step : 0) : v + by * step; // 0: no limit
            setup_.options[name] = std::to_string(v > most ? 0 : v < 0 ? most : v);
        }
        else if (what == Item::Players)
        {
            const int least = changing_ ? std::max(2, static_cast<int>(now_.match.members.size())) : 2; // nobody is thrown out by this
            setup_.players += by;
            if (setup_.players > kMaxPlayers) setup_.players = least;
            if (setup_.players < least) setup_.players = kMaxPlayers;
        }
        else if (what == Item::Traffic) setup_.options["traffic"] = option("traffic") == "0" ? "1" : "0";
        else if (what == Item::Bots) setup_.options["bots"] = std::to_string((std::atoi(option("bots").c_str()) + by + kMaxPlayers) % kMaxPlayers); // 0 to 7
        else if (what == Item::Late) setup_.lateJoin = !setup_.lateJoin;
    }

    void Pages::ok(const Item &i)
    {
        switch (i.what)
        {
        case Item::Again: if (!now_.busy) desk_.clearNotice(), desk_.connect(); break;
        case Item::Refresh: if (!now_.busy) desk_.refresh(); break;
        case Item::NewMatch: password_.clear(), changing_ = false, title_ = now_.name + "'s match", go(At::Create); break;
        case Item::Match:
            for (const Listed &m : now_.list)
                if (m.id == i.id && !now_.busy && m.sameBuild && m.players < m.setup.players && !(m.playing && !m.setup.lateJoin))
                {
                    if (m.locked) { wanted_ = m.id, password_.clear(), go(At::Password); return; }
                    desk_.join(m.id, "");
                    return;
                }
            break;
        case Item::Enter: if (!now_.busy && !password_.empty()) desk_.join(wanted_, password_); break;
        case Item::Car: if (desk_.chooseCar) desk_.chooseCar(); break;
        case Item::Map: if (desk_.chooseMap) { desk_.chooseMap(at_ == At::Lobby ? now_.match.setup.map : setup_.map); break; } [[fallthrough]];
        case Item::Balance: case Item::Mode: case Item::Scoring: case Item::Kills: case Item::Points: case Item::Minutes: case Item::Players: case Item::Bots: case Item::Traffic: case Item::Late: for (const Item &m : items()) if (m.what == Item::Make) { ok(m); break; } break; // left and right change them; X goes on
        case Item::Title: case Item::Password: for (const Item &m : items()) if (m.what == Item::Make) { ok(m); break; } break;
        case Item::Make:
            if (now_.busy) break;
            if (changing_) { desk_.setup(setup_), changing_ = false, go(At::Lobby); break; }
            setup_.title = title_.empty() ? now_.name + "'s match" : title_, desk_.create(setup_, password_);
            break;
        case Item::Ready:
            for (const Member &m : now_.match.members) if (m.slot == now_.match.slot && !now_.busy) desk_.ready(!m.ready);
            break;
        case Item::Start: if (!now_.busy && enough() && everybodyReady()) desk_.start(); break;
        case Item::Setup: setup_ = now_.match.setup, go(At::Create), changing_ = true; break;
        case Item::Leave: if (sure_) sure_ = false, desk_.leave(); else sure_ = true; break;
        }
    }

    void Pages::lobbyMap(const std::string &id)
    {
        if (!now_.match.isHost() || now_.match.playing || now_.match.setup.map == id) return;
        Setup s = now_.match.setup;
        s.map = id, desk_.setup(s);
    }

    void Pages::press(Press p)
    {
        follow();
        const std::vector<Item> all = items();
        const int n = static_cast<int>(all.size());
        const bool asked = sure_;
        if (p != Press::Ok && p != Press::Back) sure_ = false;
        // Left and right change a setting. In the lobby the car and the level have the game's own screens, when there are any.
        const auto turns = [&](Item::What w) { return at_ == At::Create || (w == Item::Car && !desk_.chooseCar) || (w == Item::Map && !desk_.chooseMap); };
        switch (p)
        {
        case Press::Up: if (n) focus_ = (focus_ + n - 1) % n; break;
        case Press::Down: if (n) focus_ = (focus_ + 1) % n; break;
        case Press::Left: if (n && turns(all[focus_].what)) change(all[focus_].what, -1); break;
        case Press::Right: if (n && turns(all[focus_].what)) change(all[focus_].what, 1); break;
        case Press::Ok: if (n) { if (all[focus_].what != Item::Leave) sure_ = false; ok(all[focus_]); } break;
        case Press::Refresh: if (at_ == At::List && !now_.busy) desk_.refresh(); break;
        case Press::Kick: break; // the game asks which player; Desk::kick
        case Press::Back:
            desk_.clearNotice();
            if (at_ == At::Connecting || at_ == At::List) go(At::Closed);
            else if (at_ == At::Password) password_.clear(), go(At::List);
            else if (at_ == At::Create) { const bool lobby = changing_; changing_ = false, password_.clear(), go(lobby ? At::Lobby : At::List); }
            else if (at_ == At::Lobby) { focus_ = n - 1; sure_ = !asked; } // on LEAVE, which asks once
            break;
        }
        follow();
    }

    void Pages::type(char32_t c)
    {
        const std::vector<Item> all = items();
        const bool here = at_ == At::Password || (at_ == At::Create && focus_ < static_cast<int>(all.size()) && all[focus_].what == Item::Password);
        if (at_ == At::Create && focus_ < static_cast<int>(all.size()) && all[focus_].what == Item::Title)
        {
            if (c == 8) { if (!title_.empty()) title_.pop_back(); }
            else if (c >= 32 && c < 127 && title_.size() < 24 && !(c == 32 && title_.empty())) title_ += static_cast<char>(c);
        }
        if (!here) return;
        if (c == 8) { if (!password_.empty()) password_.pop_back(); }
        else if (c > 32 && c < 127 && password_.size() < 32) password_ += static_cast<char>(c);
    }

    Page Pages::page()
    {
        follow();
        Page g;
        g.notice = now_.notice, g.busy = now_.busy;
        const auto playersOf = [](const Setup &s, int in) { return std::to_string(in) + "/" + std::to_string(s.players); };
        switch (at_)
        {
        case At::Connecting: g.title = "ONLINE"; if (now_.where != Lobby::Where::Offline || now_.busy) g.help = "CONNECTING"; break;
        case At::List: g.title = "LOBBY"; g.look = Look::List, g.head = {"GAME", "TYPE", "LEVEL", "#", "STATE"}; if (now_.list.empty()) g.help = now_.busy ? "LOOKING FOR MATCHES" : "NO MATCHES RIGHT NOW"; break;
        case At::Create: g.title = changing_ ? "GAME SETUP" : "CREATE GAME"; g.look = Look::Setup; if (changing_) g.map = setup_.map, g.count = name(choices_.maps, setup_.map), g.name = now_.match.setup.title; break;
        case At::Password: g.title = "PASSWORD"; g.help = "TYPE THE PASSWORD ON THE KEYBOARD"; break;
        case At::Lobby: g.title = "WAITING ROOM"; g.look = Look::Lobby, g.name = now_.match.setup.title; break;
        default: break;
        }
        const std::vector<Item> all = items();
        if (at_ == At::Create) g.help = !changing_ ? "LEVEL AND RULES ARE SET IN THE LOBBY" : "LEFT AND RIGHT: CHANGE A SETTING";
        for (size_t k = 0; k < all.size(); ++k)
        {
            Row r;
            r.chosen = static_cast<int>(k) == focus_;
            switch (all[k].what)
            {
            case Item::Match:
                for (const Listed &m : now_.list) if (m.id == all[k].id)
                {
                    r.left = m.setup.title;
                    r.cols = {shortly(name(choices_.modes, m.setup.mode)), name(choices_.maps, m.setup.map), playersOf(m.setup, m.players)};
                    r.right = !m.sameBuild ? "VERSION" : m.players >= m.setup.players ? "FULL" : m.playing ? "PLAYING" : m.locked ? "LOCKED" : "OPEN";
                    const bool full = m.players >= m.setup.players, late = m.playing && !m.setup.lateJoin;
                    r.usable = m.sameBuild && !full && !late;
                    if (r.chosen && g.help.empty()) g.help = !m.sameBuild ? "ANOTHER VERSION OF THE GAME" : full ? "FULL" : late ? "ALREADY PLAYING" : m.playing ? "JOIN THE RUNNING MATCH" : "HOST: " + m.host;
                }
                break;
            case Item::NewMatch: r.left = "HOST NEW GAME"; break;
            case Item::Refresh: r.left = "REFRESH LIST", r.usable = !now_.busy; break;
            case Item::Again: r.left = "TRY AGAIN"; break;
            case Item::Mode: r.left = "MODE", r.right = name(choices_.modes, setup_.mode), r.setting = true; break;
            case Item::Map: r.left = at_ == At::Lobby ? "SELECT LEVEL" : "LEVEL", r.right = name(choices_.maps, at_ == At::Lobby ? now_.match.setup.map : setup_.map), r.setting = true; break;
            case Item::Balance: r.left = "BALANCE", r.right = name(balances(), option("balance").empty() ? "tmbo" : option("balance")), r.setting = true; if (r.chosen) g.help = option("balance") == "tamed" ? "AXEL, CRAZY 8 AND WARTHOG TONED DOWN" : "AS IN TWISTED METAL: BLACK ONLINE"; break;
            case Item::Scoring: r.left = "SCORING", r.right = name(scorings(), option("scoring")), r.setting = true; if (r.chosen) g.help = explain(option("scoring")); break;
            case Item::Kills: case Item::Points: case Item::Minutes:
            {
                const std::string v = option(all[k].what == Item::Kills ? "kills" : all[k].what == Item::Points ? "points" : "minutes");
                r.left = all[k].what == Item::Kills ? "KILL LIMIT" : all[k].what == Item::Points ? "SCORE LIMIT" : "TIME LIMIT", r.setting = true;
                r.right = v.empty() || v == "0" ? "NONE" : all[k].what == Item::Minutes ? v + " MINUTES" : v;
                break;
            }
            case Item::Players: r.left = "PLAYERS", r.right = std::to_string(setup_.players), r.setting = true; break;
            case Item::Traffic: r.left = "TRAFFIC", r.right = option("traffic") == "0" ? "OFF" : "ON", r.setting = true; if (r.chosen) g.help = "THE OTHER CARS ON THE ROAD"; break;
            case Item::Bots: r.left = "BOTS", r.right = option("bots").empty() ? "2" : option("bots") == "0" ? "NONE" : option("bots"), r.setting = true; if (r.chosen) g.help = "A PLAYER WHO JOINS TAKES THE PLACE OF A BOT"; break;
            case Item::Late: r.left = "JOIN MID MATCH", r.right = setup_.lateJoin ? "YES" : "NO", r.setting = true; break;
            case Item::Title: r.left = "NAME", r.right = title_ + (r.chosen ? "_" : ""); if (r.chosen) g.help = "TYPE ON THE KEYBOARD"; break;
            case Item::Password: r.left = "PASSWORD", r.right = password_.empty() ? "NONE" : std::string(password_.size(), '*'); if (r.chosen) g.help = "TYPE ON THE KEYBOARD"; break;
            case Item::Make: r.left = changing_ ? "DONE" : "CREATE GAME", r.usable = !now_.busy; break;
            case Item::Enter: r.left = "JOIN", r.right = std::string(password_.size(), '*'), r.usable = !password_.empty() && !now_.busy; break;
            case Item::Ready: r.left = "READY"; for (const Member &m : now_.match.members) if (m.slot == now_.match.slot) r.right = m.ready ? "YES" : "NO"; break;
            case Item::Start:
                r.left = "START GAME", r.usable = enough() && everybodyReady();
                if (r.chosen && !r.usable) g.help = now_.match.members.size() < 2 ? "WAITING FOR PLAYERS" : "NOT EVERYBODY IS READY";
                break;
            case Item::Car: r.left = "SELECT CAR", r.right = name(choices_.cars, car_), r.setting = true; break;
            case Item::Setup: r.left = "GAME SETUP"; break;
            case Item::Leave: r.left = sure_ ? "REALLY LEAVE?" : "LEAVE GAME"; break;
            }
            g.rows.push_back(std::move(r));
        }
        if (at_ == At::Lobby)
        {
            const Setup &s = now_.match.setup;
            g.map = s.map, g.count = std::to_string(now_.match.members.size()) + " OF " + std::to_string(s.players) + " PLAYERS";
            const auto value = [&](const char *o) { const auto i = s.options.find(o); return i == s.options.end() || i->second == "0" ? std::string() : i->second; };
            g.info = {{"LEVEL", name(choices_.maps, s.map)}, {"MODE", name(choices_.modes, s.mode)}};
            for (const auto &[o, what, unit] : {std::tuple{"minutes", "TIME LIMIT", " MIN."}, {"points", "SCORE LIMIT", ""}, {"kills", "KILL LIMIT", ""}})
                if (const std::string v = value(o); !v.empty()) g.info.push_back({what, v + unit});
            if (!value("scoring").empty()) g.info.push_back({"SCORING", name(scorings(), value("scoring"))});
            g.info.push_back({"BALANCE", value("balance").empty() ? "TMB ONLINE" : name(balances(), value("balance"))});
            { const auto i = s.options.find("bots"); g.info.push_back({"BOTS", i == s.options.end() ? "2" : i->second == "0" ? "NONE" : i->second}); }
            g.info.push_back({"JOIN MID MATCH", s.lateJoin ? "YES" : "NO"});
            std::vector<Member> all8 = now_.match.members;
            std::sort(all8.begin(), all8.end(), [](const Member &a, const Member &b) { return a.slot < b.slot; });
            for (const Member &m : all8) g.people.push_back({m.name, m.slot == now_.match.host ? "HOST" : m.ready ? "READY" : "WAITING", m.slot == now_.match.slot, true, false});
        }
        switch (at_)
        {
        case At::List: g.hints = {{"X", "select"}, {"S", "refresh"}, {"T", "back"}}; break;
        case At::Create: g.hints = {{"X", "create"}, {"T", "back"}}; if (changing_) g.hints[0].second = "apply"; if (focus_ < static_cast<int>(all.size()) && all[focus_].what == Item::Map && desk_.chooseMap) g.hints[0].second = "choose level"; break;
        case At::Lobby: g.hints = {{"X", "select"}, {"T", "leave"}}; if (focus_ < static_cast<int>(all.size()) && all[focus_].what == Item::Car && desk_.chooseCar) g.hints[0].second = "choose car"; if (focus_ < static_cast<int>(all.size()) && all[focus_].what == Item::Map && desk_.chooseMap) g.hints[0].second = "choose level"; break;
        case At::Password: g.hints = {{"X", "join"}, {"T", "back"}}; break;
        default: g.hints = {{"X", "select"}, {"T", "back"}}; break;
        }
        return g;
    }
}
