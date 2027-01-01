// From the lobby into the match and back: owns the session and the chat while the player is in a match's lobby, lets the game load,
// runs Match while it plays. Works the same for the internet (Lobby) and the local network (Lan). Everything but receiver() is
// called on the game's thread; a small thread of its own keeps the connection alive while the game loads and draws nothing.
#pragma once
#include "chat.h"
#include "match.h"

#include <condition_variable>

namespace tw::net
{
    class Room
    {
    public:
        enum class Stage { Out, Lobby, Gathering, Loading, Playing }; // Gathering: which eight cars are in it? A moment only
        struct Options
        {
            std::string maps = "online/maps";        // folder
            Ghost::Way way = Ghost::Way::Smooth;     // the test switch: Classic is TMB Online's own way of moving the others
            uint64_t gather = 3000;                  // ms the host waits at most; who has not said his car by then gets one
        uint64_t showEnd = 12000;                // ms the result stays before the lobby's host ends the match
        std::function<void()> stop{};            // Lobby::stop; of() fills it in
        uint64_t answer = 15000;                 // ms for the host's word about the cars
        };
        // `state`, `send`: of Lobby or Lan. Give receiver() to their `receive` before connect().
        Room(std::function<Lobby::State()> state, Session::Send send, Game &game, Options options);
        template <class L> static std::unique_ptr<Room> of(L &lobby, Game &game, Options options)
        {
            if (!options.stop) options.stop = [&lobby] { lobby.stop(); };
            auto r = std::make_unique<Room>([&lobby] { return lobby.state(); }, [&lobby](int to, const uint8_t *d, size_t n) { lobby.link().send(to, d, n); }, game, std::move(options));
            lobby.receive = r->receiver();
            return r;
        }
        ~Room();                                     // before the lobby's

        // For the link's thread. May be called after the room is gone: then it does nothing.
        std::function<void(int slot, const uint8_t *data, size_t size)> receiver() const;
        void car(uint16_t kind);                     // the player's choice, in the lobby. Who comes into a running match gets the car of his slot
        uint16_t driving() const { return garage_ && stage_ >= Stage::Loading ? garage_->kinds[state_.match.slot] : car_; }
        void frame(uint64_t now);                    // every drawn frame, in the menus too
        void before(uint64_t now);                   // every 1/60 s step; the first one means: the level is loaded
        void after(uint64_t now);

        uint16_t wants(int slot) const { return slot == state_.match.slot ? car_ : slot >= 0 && slot < kCars ? kinds_[slot] : 0; } // in the lobby; 0: not said yet
        Stage stage() const { return stage_; }
        Match *match() { return match_.get(); }
        Chat &chat() { return chat_; }
        void stopMatch() { if (state_.match.isHost() && options_.stop) options_.stop(); } // the lobby's host, before its time
        const std::string &error() const { return error_; } // why no match began
        const Lobby::State &lobby() const { return state_; }

    private:
        void pump();
        std::vector<Session::Input> mail();
        void leave();
        void gather(uint64_t now);
        void fail(const std::string &why);
        void sayCar(uint64_t now);
        std::vector<int> slots() const;

        const std::function<Lobby::State()> ask_;
        const Session::Send send_;
        Game &game_;
        const Options options_;
        Lobby::State state_;
        Stage stage_ = Stage::Out;
        std::shared_ptr<Session> session_;           // shared: the two other threads may just be using it
        struct Door { std::mutex m; std::shared_ptr<Session> session; };
        const std::shared_ptr<Door> door_ = std::make_shared<Door>(); // where packets come in
        std::unique_ptr<Match> match_;
        std::optional<MapData> map_;
        Chat chat_;
        std::string error_;
        uint16_t car_ = 0x20;
        std::array<uint16_t, kCars> kinds_{};    // what they want to drive
        std::optional<Garage> garage_;               // what this match loads, by the host's word
        std::array<Game::Car, kCars> loaded_{};
        uint64_t asked_ = 0, ended_ = 0;
        uint64_t since_ = 0;
        bool late_ = false, refused_ = false;
        uint32_t id_ = 0;
        std::vector<int> in_;
        std::vector<Session::Input> early_;          // came before the match could take it

        mutable std::mutex m_;
        std::condition_variable wake_;
        std::deque<Session::Input> mail_;            // events; of a car's state only the newest counts
        std::map<int, Session::Input> cars_;
        bool stop_ = false;
        std::thread pump_;
    };
}
