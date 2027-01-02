#include "room.h"

#include <algorithm>

namespace tw::net
{
    Room::Room(std::function<Lobby::State()> state, Session::Send send, Game &game, Options options)
        : ask_(std::move(state)), send_(std::move(send)), game_(game), options_(std::move(options)), pump_([this] { pump(); }) {}

    Room::~Room()
    {
        { std::lock_guard l(m_); stop_ = true; }
        wake_.notify_all();
        pump_.join();
        { std::lock_guard l(door_->m); door_->session.reset(); }
        if (stage_ == Stage::Loading || stage_ == Stage::Playing) game_.end();
    }

    std::function<void(int, const uint8_t *, size_t)> Room::receiver() const
    {
        return [door = door_](int slot, const uint8_t *data, size_t size)
        {
            std::shared_ptr<Session> s;
            { std::lock_guard l(door->m); s = door->session; }
            if (s) s->receive(slot, data, size, Link::now());
        };
    }

    void Room::pump()
    {
        std::unique_lock l(m_);
        while (!stop_)
        {
            if (const auto s = session_)
            {
                l.unlock();
                auto in = s->poll(Link::now());
                l.lock();
                if (s == session_)
                    for (auto &i : in)
                    {
                        if (const auto *c = std::get_if<0>(&i.what)) cars_.insert_or_assign(c->first, i);
                        else if (mail_.size() < 20000) mail_.push_back(std::move(i));
                    }
            }
            wake_.wait_for(l, std::chrono::milliseconds(4));
        }
    }
    std::vector<Session::Input> Room::mail()
    {
        std::lock_guard l(m_);
        std::vector<Session::Input> out(std::make_move_iterator(mail_.begin()), std::make_move_iterator(mail_.end()));
        mail_.clear();
        for (auto &c : cars_) out.push_back(std::move(c.second));
        cars_.clear();
        return out;
    }

    void Room::car(uint16_t kind) { if (Match::isKind(kind)) car_ = kind; }

    std::vector<int> Room::slots() const
    {
        std::vector<int> r;
        for (const Member &m : state_.match.members) r.push_back(m.slot);
        return r;
    }

    void Room::leave()
    {
        if (stage_ == Stage::Loading || stage_ == Stage::Playing) game_.end();
        match_.reset(), map_.reset(), early_.clear(), garage_.reset();
        { std::lock_guard l(door_->m); door_->session.reset(); }
        { std::lock_guard l(m_); session_.reset(), mail_.clear(), cars_.clear(); }
        in_.clear(), chat_.clear(), stage_ = Stage::Out, id_ = 0, refused_ = false;
    }

    void Room::sayCar(uint64_t now)
    {
        if (!session_->clockKnown()) return;
        CarState s;
        s.kind = car_, s.type = 0, s.time = session_->clock(now);
        session_->car(static_cast<uint8_t>(state_.match.slot), s, now);
    }

    void Room::frame(uint64_t now)
    {
        state_ = ask_();
        const Joined &m = state_.match;
        if (state_.where != Lobby::Where::InMatch || (id_ && id_ != m.id)) { if (stage_ != Stage::Out) leave(); if (state_.where != Lobby::Where::InMatch) return; }
        if (!session_)
        {
            auto s = std::make_shared<Session>(m.slot, send_);
            id_ = m.id, stage_ = Stage::Lobby, late_ = m.playing, error_.clear(), kinds_.fill(0);
            { std::lock_guard l(door_->m); door_->session = s; }
            std::lock_guard l(m_);
            session_ = std::move(s);
        }
        // Who is here. Only the first host comes from the lobby: then the players settle it themselves.
        const std::vector<int> here = slots();
        if (here != in_)
        {
            session_->setOrder(here);
            for (const int p : in_) if (std::find(here.begin(), here.end(), p) == here.end()) session_->setPlayer(p, false, now), kinds_[p] = 0;
            for (const int p : here) if (std::find(in_.begin(), in_.end(), p) == in_.end()) session_->setPlayer(p, true, now);
            in_ = here;
        }
        if (!session_->term() && session_->host() != m.host) session_->setHost(m.host, now);
        else if (!session_->term() && m.host == m.slot) session_->setHost(m.host, now);

        for (auto &i : mail())
        {
            if (const auto *e = std::get_if<1>(&i.what))
            {
                if (const auto *w = std::get_if<Say>(&e->event)) { chat_.heard(i.from, *w, now); continue; }
                if (const auto *g = std::get_if<Garage>(&e->event)) { if (stage_ < Stage::Loading) garage_ = *g; continue; }
                if (std::holds_alternative<GarageAsk>(e->event)) { if (garage_ && session_->isHost() && stage_ >= Stage::Loading) session_->event({static_cast<uint8_t>(m.slot), *garage_}, now, i.from); continue; }
                if (match_) match_->take(i, now);
                else if (stage_ != Stage::Lobby || m.playing) { if (early_.size() < 20000) early_.push_back(std::move(i)); }
                continue;
            }
            const auto &c = std::get<0>(i.what);
            if (Match::isKind(c.second.kind) && std::find(here.begin(), here.end(), c.first) != here.end()) kinds_[c.first] = c.second.kind;
            if (match_) match_->take(i, now);
        }
        for (const Say &w : chat_.out()) session_->event({static_cast<uint8_t>(m.slot), w}, now);
        chat_.follow(m.members, m.slot, session_->term() ? session_->host() : -1, session_->alone(now), now);

        if (!m.playing)
        {
            if (stage_ == Stage::Loading || stage_ == Stage::Playing) game_.end();
            if (stage_ != Stage::Lobby) match_.reset(), map_.reset(), early_.clear(), garage_.reset(), session_->setBots(0), stage_ = Stage::Lobby;
            late_ = refused_ = false;
        }
        else if (stage_ == Stage::Lobby && !refused_) stage_ = Stage::Gathering, since_ = now, asked_ = 0;
        if (stage_ != Stage::Playing) sayCar(now);
        if (stage_ == Stage::Gathering) gather(now);
        if (match_) match_->players(here, now);
        if (!match_ || !match_->over()) ended_ = 0;
        else if (!ended_) ended_ = now;
        else if (now > ended_ + options_.showEnd && m.isHost() && options_.stop) ended_ = now, options_.stop();
    }

    void Room::fail(const std::string &why) { error_ = why, map_.reset(), refused_ = true, stage_ = Stage::Lobby; } // the page shows it; nobody is thrown out

    void Room::gather(uint64_t now)
    {
        const Setup &s = state_.match.setup;
        const int self = state_.match.slot;
        if (!session_->clockKnown() || !session_->term())
        {
            if (now > since_ + options_.answer) fail("The host does not answer");
            return;
        }
        if (session_->isHost())
        {
            kinds_[self] = car_;
            if (std::any_of(in_.begin(), in_.end(), [&](int p) { return !kinds_[p]; }) && now < since_ + options_.gather) return;
            Garage g;
            const auto o = s.options.find("bots");
            int bots = o == s.options.end() || o->second.size() != 1 || o->second[0] < '0' || o->second[0] >= '0' + kCars ? 2 : o->second[0] - '0';
            for (int c = kCars - 1; c >= 0; --c)
            {
                const bool person = std::find(in_.begin(), in_.end(), c) != in_.end();
                g.kinds[c] = person && kinds_[c] ? kinds_[c] : Match::spareKind(id_, c);
                if (!person && bots > 0) g.bots |= static_cast<uint8_t>(1 << c), --bots;
            }
            garage_ = g;
            session_->event({static_cast<uint8_t>(self), g}, now);
        }
        else if (!garage_)
        {
            if (!asked_ || now > asked_ + 1000) asked_ = now, session_->event({static_cast<uint8_t>(self), GarageAsk{}}, now, session_->host());
            if (now > since_ + options_.answer) fail("The host does not answer");
            return;
        }
        std::string why;
        map_ = loadMap(options_.maps, s.map, why);
        const uint8_t bots = Match::botSlots(in_, garage_->bots);
        for (int c = 0; c < kCars; ++c)
            loaded_[c] = {garage_->kinds[c], c == self ? Owner::Mine : bots >> c & 1 ? (session_->isHost() ? Owner::MyBot : Owner::HostBot)
                                             : std::find(in_.begin(), in_.end(), c) != in_.end() ? Owner::Other : Owner::Nobody};
        const auto balance = s.options.find("balance");
        game_.tamed(balance != s.options.end() && balance->second == "tamed");
        const auto traffic = s.options.find("traffic");
        game_.traffic(traffic == s.options.end() || traffic->second != "0");
        if (!map_ || !game_.start(loaded_, self, s.map, s.mode)) { fail(why.empty() ? "The level cannot be loaded" : why); return; }
        error_.clear();
        session_->setBots(bots);                     // from now on the host may speak for them
        stage_ = Stage::Loading;
    }

    void Room::before(uint64_t now)
    {
        if (stage_ == Stage::Loading)
        {
            const auto &o = state_.match.setup.options;
            const auto on = [&](const char *name) { const auto x = o.find(name); return x == o.end() || x->second != "0"; };
            Match::Start s;
            s.self = state_.match.slot, s.cars = loaded_, s.botCars = garage_->bots, s.seed = id_, s.late = late_, s.relics = on("relics"), s.way = options_.way, s.rules = ScoreRules::of(o);
            match_ = std::make_unique<Match>(*session_, game_, std::move(*map_), s, in_, now);
            map_.reset(), stage_ = Stage::Playing;
            for (const auto &i : early_) match_->take(i, now);
            early_.clear();
        }
        if (match_) match_->before(now);
    }
    void Room::after(uint64_t now) { if (match_) match_->after(now); }
}
