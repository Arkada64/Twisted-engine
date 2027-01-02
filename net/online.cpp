#include "online.h"

#include <algorithm>
#include <random>

namespace tw::net
{
    const std::vector<Choice> &Online::cars()
    {
        static const std::vector<Choice> all = []
        {
            const char *const names[] = {"ROADKILL", "YELLOW JACKET", "OUTLAW", "SPECTRE", "CRAZY 8", "SWEET TOOTH", "BRIMSTONE", "JUNKYARD DOG", "SHADOW", "MR. GRIMM", "AXEL", "WARTHOG", "DARKSIDE", "MANSLAUGHTER", "MINION"};
            std::vector<Choice> r;
            for (const char *n : names) r.push_back({std::to_string((r.size() + 1) * 0x20), n});
            return r;
        }();
        return all;
    }
    const std::vector<Choice> &Online::maps()
    {
        // All of the game's, with the names TMB Online gives them.
        static const std::vector<Choice> all{{"suburb", "SUBURBS"}, {"junkyard", "JUNKYARD"}, {"freeway", "FREEWAY"}, {"prison", "PRISON PASSAGE"}, {"rooftop", "SKYSCRAPERS"}, {"city", "DOWNTOWN"},
                                             {"loop", "HIGHWAY LOOP"}, {"death1", "ELEVATORS"}, {"death2", "SNOWY ROADS"}, {"death3", "POWER PLANT"}, {"death4", "DOGPOUND"}, {"death5", "SEWERS"},
                                             {"death6", "DRIVE-IN MOVIE"}, {"rooftop2", "SKYSCRAPERS 2"}, {"stadium", "MINION'S STADIUM"}, {"ship", "PRISON SHIP"}, {"asylum", "BLACKFIELD ASYLUM"},
                                             {"minicity", "MINICITY"}, {"miniburb", "MINIBURB"}, {"junk2", "JUNKYARD 2"}, {"roofboss", "WARHAWK'S ROOFTOP"}};
        return all;
    }

    Online::Online(Settings settings, Game &game, std::function<void(Room *)> attach) : settings_(std::move(settings)), game_(game), attach_(std::move(attach)), name_(settings_.name), car_(cars()[0].id)
    {
        hud_.leave = [this] { leave(); };
        if (name_.empty()) name_ = "Player-" + std::to_string(1000 + std::random_device{}() % 9000);
    }
    Online::~Online()
    {
        attach_(nullptr);                            // first: the game is not asked for anything any more
        close();
        if (closing_.joinable()) closing_.join();
    }

    void Online::close()
    {
        if (pages_) car_ = pages_->car();
        pages_.reset(), room_.reset(), problem_.clear();
        if (!lobby_ && !lan_) return;
        attach_(nullptr);
        if (lan_) lan_->leave();
        if (closing_.joinable()) closing_.join();
        closing_ = std::thread([a = std::move(lobby_), b = std::move(lan_)]() mutable { a.reset(), b.reset(); });
    }

    void Online::open(bool lan)
    {
        close();
        Room::Options o;
        o.maps = settings_.maps;
        Desk desk;
        Choices c{{{"deathmatch", "DEATHMATCH"}}, maps(), cars()};
        c.alone = settings_.alone;
        if (lan)
        {
            if (closing_.joinable()) closing_.join(); // it may still have the port
            Lan::Options l;
            l.door = settings_.lanDoor, l.onlyThisPc = settings_.onlyThisPc, l.alone = settings_.alone;
            lan_ = std::make_unique<Lan>(settings_.build, l);
            room_ = Room::of(*lan_, game_, o);
            desk = Desk::of(*lan_, name_);
        }
        else
        {
            ServerAddress a;
            if (settings_.server.empty()) { problem_ = "THERE IS NO SERVER YET"; return; }
            if (!ServerAddress::parse(settings_.server, a)) { problem_ = "THE SERVER'S ADDRESS IS WRONG"; return; }
            lobby_ = std::make_unique<Lobby>(a, settings_.build, settings_.pass);
            room_ = Room::of(*lobby_, game_, o);
            desk = Desk::of(*lobby_, name_);
        }
        if (settings_.chooseCar) desk.chooseCar = [this] { settings_.chooseCar(room_->wants(room_->lobby().match.slot), [this](uint16_t kind) { car(kind); }); };
        if (settings_.chooseMap) desk.chooseMap = [this](const std::string &now)
        {
            std::vector<std::string> open;
            for (const Choice &m : maps()) open.push_back(m.id);
            settings_.chooseMap(now, open, [this](const std::string &id) { if (pages_) pages_->map(id); });
        };
        pages_ = std::make_unique<Pages>(std::move(desk), std::move(c));
        attach_(room_.get());
        pages_->car(car_), room_->car(static_cast<uint16_t>(std::atoi(car_.c_str())));
        pages_->open();
    }

    bool Online::page(Page &out)
    {
        out = {};
        if (!problem_.empty())
        {
            out.title = "ONLINE", out.notice = problem_;
            out.rows.push_back({"BACK", "", true});
            return true;
        }
        if (!pages_) return false;
        room_->frame(Link::now());                   // may start the match
        out = pages_->page();
        if (pages_->at() == Pages::At::Closed) { close(); return false; }
        if (pages_->at() == Pages::At::Playing)
        {
            out.title = room_->lobby().match.setup.title, out.notice = room_->error();
            if (out.notice.empty()) out.help = "LOADING";
            out.rows.assign(1, {"LEAVE", "", true}), out.look = Look::Plain;
        }
        if (pages_->at() == Pages::At::List) out.title = lan_ ? "LAN LOBBY" : "ONLINE LOBBY";
        if (pages_->at() == Pages::At::Lobby)
        {
            std::vector<Member> in = room_->lobby().match.members;
            std::sort(in.begin(), in.end(), [](const Member &a, const Member &b) { return a.slot < b.slot; });
            for (size_t k = 0; k < out.people.size() && k < in.size(); ++k)
            {
                std::string car;
                for (const Choice &c : cars()) if (std::atoi(c.id.c_str()) == room_->wants(in[k].slot)) car = c.name;
                std::string ping;
                if (in[k].slot != room_->lobby().match.slot)
                    if (const Link::State s = lan_ ? lan_->link().state(in[k].slot) : lobby_->link().state(in[k].slot); s.heard) ping = std::to_string(static_cast<int>(s.rtt + 0.5));
                out.people[k].cols = {car, ping};
            }
            Chat &chat = room_->chat();
            for (const Chat::Line &l : chat.lines(chat.isOpen() ? 8 : 1, chat.isOpen(), Link::now())) out.chat.push_back({l.news ? "" : l.name, l.text, l.slot == room_->lobby().match.slot});
            out.say = chat.text(), out.chatOpen = chat.isOpen();
            if (out.chatOpen) out.hints = {{"", "enter: send"}, {"", "esc: back"}};
            else out.hints.push_back({"", "type to chat"});
        }
        return true;
    }

    void Online::press(Press p)
    {
        if (!problem_.empty()) { if (p == Press::Ok || p == Press::Back) close(); return; }
        if (!pages_) return;
        if (pages_->at() == Pages::At::Playing)
        {
            if (p == Press::Ok || p == Press::Back) leave();
            return;
        }
        // What is being written comes first: enter sends it, back drops it.
        if (Chat &chat = room_->chat(); pages_->at() == Pages::At::Lobby && !chat.text().empty() && (p == Press::Ok || p == Press::Back))
        {
            chat.key(p == Press::Ok ? 13 : 27, Link::now());
            if (chat.text().empty()) chat.open(false); // not open any more when the match begins
            return;
        }
        pages_->press(p);
        room_->car(static_cast<uint16_t>(std::atoi(pages_->car().c_str())));
    }
    void Online::type(char32_t c)
    {
        if (!pages_) return;
        if (pages_->at() != Pages::At::Lobby) { pages_->type(c); return; }
        Chat &chat = room_->chat();
        if (c == ' ' && chat.text().empty()) return;
        chat.open(true), chat.key(c, Link::now());
        if (chat.text().empty()) chat.open(false);
    }
    void Online::car(uint16_t kind) { if (pages_ && room_ && Match::isKind(kind)) pages_->car(std::to_string(kind)), room_->car(kind); }
}
