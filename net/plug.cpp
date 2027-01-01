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
        explicit Parts(Online::Settings s) : online(std::move(s), bridge, [this](Room *r) { if (r) bridge.attach(*r); else bridge.detach(); }) {}
    };
    namespace
    {
        menu::Row row(const Row &r) { return {r.left, r.right, r.chosen, r.usable, r.setting}; }
        Press press(menu::Button b)
        {
            switch (b)
            {
            case menu::Button::Up: return Press::Up;
            case menu::Button::Down: return Press::Down;
            case menu::Button::Left: return Press::Left;
            case menu::Button::Right: return Press::Right;
            case menu::Button::Ok: return Press::Ok;
            case menu::Button::Refresh: return Press::Refresh;
            default: return Press::Back;
            }
        }
    }

    Plug::Plug(Online::Settings settings) : p_(std::make_unique<Parts>(std::move(settings)))
    {
        Online *const o = &p_->online;
        menu::Pages pages;
        pages.open = [o](bool lan) { o->open(lan); };
        pages.page = [o](menu::Page &out)
        {
            Page p;
            if (!o->page(p)) return false;
            out = {};
            out.title = std::move(p.title), out.notice = std::move(p.notice), out.help = std::move(p.help), out.busy = p.busy;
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
