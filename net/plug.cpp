#include "plug.h"
#include "bridge.h"
#include "tmb_multiplayer.h"

namespace tw::net
{
    namespace menu = tmb::multiplayer;
    struct Plug::Parts
    {
        Bridge bridge;
        Online online;
        explicit Parts(Online::Settings s) : online(std::move(s), bridge, [this](Room *r) { if (r) bridge.attach(*r, online.hud()); else bridge.detach(); }) {}
    };
    namespace
    {
        menu::Row row(const Row &r) { return {r.left, r.right, r.chosen, r.usable, r.setting, r.cols}; }
    }

    Plug::Plug(Online::Settings settings)
    {
        settings.chooseCar = [](uint16_t now, std::function<void(uint16_t)> picked) { menu::chooseCar(now, [picked = std::move(picked)](uint32_t kind) { picked(static_cast<uint16_t>(kind)); }); };
        settings.chooseMap = [](const std::string &now, const std::vector<std::string> &open, std::function<void(const std::string &)> picked) { menu::chooseLevel(now, open, std::move(picked)); };
        p_ = std::make_unique<Parts>(std::move(settings));
        Online *const o = &p_->online;
        menu::Pages pages;
        pages.open = [o](bool lan) { o->open(lan); };
        pages.page = [o](menu::Page &out)
        {
            Page p;
            if (!o->page(p)) return false;
            out = {};
            out.title = std::move(p.title), out.notice = std::move(p.notice), out.help = std::move(p.help), out.busy = p.busy;
            out.look = static_cast<menu::Look>(p.look), out.name = std::move(p.name), out.count = std::move(p.count), out.map = std::move(p.map), out.head = std::move(p.head);
            out.info = std::move(p.info), out.hints = std::move(p.hints), out.say = std::move(p.say), out.chatOpen = p.chatOpen;
            for (Spoken &s : p.chat) out.chat.push_back({std::move(s.who), std::move(s.text), s.own});
            for (const Row &r : p.rows) out.rows.push_back(row(r));
            for (const Row &r : p.people) out.people.push_back(row(r));
            return true;
        };
        pages.press = [o](menu::Button b) { o->press(press(b)); };
        pages.type = [o](char32_t c) { o->type(c); };
        pages.closed = [o] { o->close(); };
        menu::setPages(std::move(pages));
    }
    Plug::~Plug() { menu::setPages({}); }
}
