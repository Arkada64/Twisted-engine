// The launcher's log-in: Discord in the player's own browser, and from there back to his own PC. Our server decides who gets in.
// Nothing here sees a Discord password. The launcher keeps one secret text (encrypted, see keep); the game gets only a pass for a day.
// Every call returns at once; the work is done on a thread of its own. The launcher asks for the state each time it draws.
#pragma once
#include "https.h"

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

namespace tw::net
{
    class Login
    {
    public:
        enum class Where
        {
            Checking, // the kept log-in is being tried, or the server asked
            Offline,  // the server does not answer; retry() tries again. A kept log-in stays kept
            Out,      // not logged in: start()
            Browser,  // waiting for the player in his browser: cancel()
            In        // name is his
        };
        struct State
        {
            Where where = Where::Checking;
            std::string name, notice; // notice: why it did not work, to show as it is
            std::string invite;       // the way into our Discord server: show a button for it when the notice says to join. https://discord.gg/ or empty
            std::string news;         // from the server, after a pass
            bool passing = false;     // askPass() is under way
        };
        struct Options
        {
            ServerAddress server;
            std::string kept;                                   // what keep() was given last, or empty
            std::function<void(const std::string &)> keep;      // store this, encrypted for this Windows user; empty: delete it. On the login's thread
            std::function<void(const std::string &)> browser;   // open this address in the player's browser. On the login's thread
            std::string discord = "https://discord.com/oauth2/authorize"; // tests
            int waitSeconds = 300;
        };
        explicit Login(Options o);
        ~Login();

        void start();
        void cancel();
        void retry();
        void logout();
        void askPass();                    // before the game is started
        bool takePass(std::string &pass);  // true once, when it is there. Give it to the game as TMB_PASS in its environment, nowhere else
        State state() const;

    private:
        void add(std::function<void()> j);
        void work();
        void look();
        void go();
        bool fetch(const char *method, const char *path, const std::string &token, const std::string &body, class Json &out, std::string &code);
        void set(Where w, const std::string &notice = "");

        const Options o_;
        Https https_;
        std::string token_;                // the worker's
        mutable std::mutex m_;
        std::condition_variable wake_;
        std::deque<std::function<void()>> jobs_;
        State state_;
        std::string pass_;
        std::atomic<bool> stop_{false}, cancel_{false};
        std::thread worker_;
    };
    // For the tests too.
    std::string urlText(const std::string &s);          // %XX for everything that is not plain
    std::string base64url(const uint8_t *d, size_t n);
}
