#include "online.h"

#include <random>

namespace tw::net
{
    const std::vector<Choice> &Online::cars()
    {
        static const std::vector<Choice> all = []
        {
            const char *const names[] = {"ROADKILL", "YELLOW JACKET", "OUTLAW", "SPECTRE", "CRAZY 8", "SWEET TOOTH", "BRIMSTONE", "JUNKYARD DOG", "SHADOW", "MR. GRIMM", "AXEL", "WARTHOG", "DARKSIDE", "MANSLAUGHTER"};
            std::vector<Choice> r;                   // without Minion, as for the cars that are only loaded (Match::spareKind)
            for (const char *n : names) r.push_back({std::to_string((r.size() + 1) * 0x20), n});
            return r;
        }();
        return all;
    }
    const std::vector<Choice> &Online::maps()
    {
        static const std::vector<Choice> all{{"suburb", "SUBURBS"}, {"junkyard", "JUNKYARD"}, {"freeway", "FREEWAY"}, {"prison", "PRISON PASSAGE"}, {"rooftop", "SKYSCRAPERS"}, {"city", "DOWNTOWN"},
                                             {"loop", "HIGHWAY LOOP"}, {"death1", "SNOWY ROADS"}, {"death2", "DRIVE-IN MOVIE"}, {"stadium", "MINION'S STADIUM"}, {"asylum", "BLACKFIELD ASYLUM"}, {"roofboss", "WARHAWK'S ROOFTOP"}};
        return all;
    }

    Online::Online(Settings settings, Game &game, std::function<void(Room *)> attach) : settings_(std::move(settings)), game_(game), attach_(std::move(attach)), name_(settings_.name), car_(cars()[0].id)
    {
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
        Choices c{{{"deathmatch", "DEATHMATCH"}}, maps(), cars()};
        if (lan)
        {
            if (closing_.joinable()) closing_.join(); // it may still have the port
            Lan::Options l;
            l.door = settings_.lanDoor, l.onlyThisPc = settings_.onlyThisPc, l.alone = c.alone = settings_.alone;
            lan_ = std::make_unique<Lan>(settings_.build, l);
            room_ = Room::of(*lan_, game_, o);
            pages_ = std::make_unique<Pages>(Desk::of(*lan_, name_), std::move(c));
        }
        else
        {
            ServerAddress a;
            if (settings_.server.empty()) { problem_ = "THERE IS NO SERVER YET"; return; }
            if (!ServerAddress::parse(settings_.server, a)) { problem_ = "THE SERVER'S ADDRESS IS WRONG"; return; }
            lobby_ = std::make_unique<Lobby>(a, settings_.build);
            room_ = Room::of(*lobby_, game_, o);
            pages_ = std::make_unique<Pages>(Desk::of(*lobby_, name_), std::move(c));
        }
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
            out.rows.assign(1, {"LEAVE", "", true});
        }
        return true;
    }

    void Online::press(Press p)
    {
        if (!problem_.empty()) { if (p == Press::Ok || p == Press::Back) close(); return; }
        if (!pages_) return;
        if (pages_->at() == Pages::At::Playing)
        {
            if (p == Press::Ok || p == Press::Back) lobby_ ? lobby_->leave() : lan_->leave();
            return;
        }
        pages_->press(p);
        room_->car(static_cast<uint16_t>(std::atoi(pages_->car().c_str())));
    }
    void Online::type(char32_t c) { if (pages_) pages_->type(c); }
}
