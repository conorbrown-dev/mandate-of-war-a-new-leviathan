// The multiplayer lobby (net/): its messages round-trip and nothing else is accepted,
// and two lobbies joined in memory agree on settings and start only when both are
// ready for the same ones.
#include <algorithm>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "mow/net/lobby.hpp"
#include "mow/net/loopback.hpp"
#include "mow/net/wire.hpp"
#include "mow/sim/rng.hpp"
#include "test_framework.hpp"

using namespace mow::net;

namespace {

void check(bool ok, const std::string& reason) {
    if (!ok) throw std::runtime_error(reason);
}

LobbyMessage make(LobbyMessageType type) {
    LobbyMessage message;
    message.type = type;
    message.build_version = 0x0A0B0C0Du;
    message.name = "Zo\xC3\xAB";
    message.revision = 7;
    message.settings = {80, 5};
    message.ready = true;
    return message;
}

LobbyConfig config(bool host, const std::string& name, std::uint32_t build = 12) {
    LobbyConfig result;
    result.host = host;
    result.name = name;
    result.build_version = build;
    result.settings = {40, 3};
    return result;
}

struct Pair {
    LoopbackLink link;
    Lobby host;
    Lobby joiner;
    explicit Pair(std::uint32_t joiner_build = 12)
        : host(link.end(0), config(true, "Ana")), joiner(link.end(1), config(false, "Ben", joiner_build)) {}
    void run(int rounds = 6, std::uint32_t ms = 16) {
        for (int i = 0; i < rounds; ++i) {
            host.update(ms);
            joiner.update(ms);
            link.advance();
        }
    }
};

}  // namespace

TEST(lobby_messages_round_trip_and_nothing_else_is_accepted) {
    for (int type = 1; type <= 7; ++type) {
        const LobbyMessage sent = make(static_cast<LobbyMessageType>(type));
        const auto bytes = encode_lobby(sent);
        check(!bytes.empty() && bytes.size() <= kMaxLobbyMessageBytes && is_lobby_message(bytes), "encodes " + std::to_string(type));
        LobbyMessage got;
        check(decode_lobby(bytes, got) && got.type == sent.type, "decodes " + std::to_string(type));
        check(encode_lobby(got) == bytes, "means exactly those bytes " + std::to_string(type));
        Message lockstep;
        check(decode(bytes, lockstep) != DecodeError::None, "a lobby message is never a lockstep one");
        for (std::size_t length = 0; length < bytes.size(); ++length) {
            LobbyMessage unused = make(LobbyMessageType::Ping);
            unused.revision = 99;
            const std::vector<std::uint8_t> cut(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(length));
            check(!decode_lobby(cut, unused) && unused.revision == 99, "a cut message is refused whole");
        }
        auto longer = bytes;
        longer.push_back(0);
        LobbyMessage unused;
        check(!decode_lobby(longer, unused), "a longer message is refused");
    }
    LobbyMessage got;
    mow::sim::Pcg32 random(0x10BB, 3);
    for (int i = 0; i < 4000; ++i) {
        auto bytes = encode_lobby(make(static_cast<LobbyMessageType>(1 + static_cast<int>(random.next() % 7u))));
        bytes[random.next() % bytes.size()] = static_cast<std::uint8_t>(random.next());
        if (decode_lobby(bytes, got)) check(encode_lobby(got) == bytes, "an accepted damaged message means its bytes");
    }
}

TEST(lobby_names_and_settings_are_limited) {
    check(valid_lobby_name("A") && valid_lobby_name(std::string(kMaxLobbyNameBytes, 'x')), "ordinary names");
    check(valid_lobby_name("\xF0\x9F\x99\x82"), "a four byte character");
    for (const std::string& bad : {std::string(), std::string(kMaxLobbyNameBytes + 1, 'x'), std::string("a\nb"), std::string("a\0b", 3),
                                   std::string("\x7F"), std::string("\xC0\xAF"), std::string("\xE2\x82"), std::string("\xED\xA0\x80"),
                                   std::string("\xFF"), std::string("\xC2\x85")}) {
        check(!valid_lobby_name(bad), "a bad name is refused");
    }
    check(!valid_lobby_settings({0, 3}) && !valid_lobby_settings({201, 3}) && !valid_lobby_settings({40, 0}) &&
              !valid_lobby_settings({40, 21}),
          "settings out of range");
    LobbyMessage message = make(LobbyMessageType::Settings);
    message.settings.map_size_km = 9999;
    check(encode_lobby(message).empty(), "bad settings are never sent");
}

TEST(two_lobbies_greet_share_settings_and_start_when_both_are_ready) {
    Pair pair;
    check(pair.host.state() == LobbyState::Connecting && !pair.host.set_ready(true), "nothing before the link is up");
    pair.run();
    check(pair.host.state() == LobbyState::Open && pair.joiner.state() == LobbyState::Open, "both open");
    check(pair.host.peer_name() == "Ben" && pair.joiner.peer_name() == "Ana", "each knows the other's name");
    check(pair.joiner.has_settings() && pair.joiner.settings() == pair.host.settings(), "the joiner has the host's settings");
    check(!pair.host.start(), "no start before both are ready");
    check(pair.joiner.set_ready(true), "the joiner is ready");
    pair.run();
    check(pair.host.peer_ready() && !pair.host.can_start(), "the host sees it and is not ready itself");
    check(pair.host.set_ready(true) && pair.host.can_start(), "now it can start");
    check(!pair.joiner.start() && !pair.joiner.set_settings({10, 3}), "only the host starts or changes settings");

    check(pair.host.set_settings({10, 4}), "the host changes the map");
    check(!pair.host.local_ready() && !pair.host.peer_ready(), "a change clears both Ready marks at the host");
    pair.run();
    check(!pair.joiner.local_ready() && pair.joiner.settings() == LobbySettings{10, 4}, "and at the joiner");
    check(!pair.host.start(), "so it cannot start");

    check(pair.host.set_ready(true) && pair.joiner.set_ready(true), "both ready again");
    pair.run();
    check(pair.host.start(), "the host starts");
    pair.run();
    check(pair.host.state() == LobbyState::Started && pair.joiner.state() == LobbyState::Started, "both started");
    check(pair.host.settings() == LobbySettings{10, 4} && pair.joiner.settings() == LobbySettings{10, 4}, "with the same settings");
    check(pair.link.end(0).state() == LinkState::Connected && pair.link.in_flight(0) == 0 && pair.link.in_flight(1) == 0,
          "the link stays up for the match with nothing left in it");
    pair.run(10, 1000);
    pair.host.leave();
    check(pair.host.state() == LobbyState::Started && pair.link.in_flight(0) == 0, "a started lobby sends nothing more");
}

TEST(a_ready_for_old_settings_does_not_count) {
    Pair pair;
    pair.run();
    check(pair.joiner.set_ready(true), "ready for the first settings");
    check(pair.host.set_settings({20, 3}), "the host changes them while that is on its way");
    check(pair.host.set_ready(true), "the host is ready");
    pair.run();
    check(!pair.host.peer_ready() && !pair.host.can_start() && pair.host.state() == LobbyState::Open,
          "the old Ready counts for nothing");
}

TEST(different_builds_are_refused_in_the_lobby) {
    Pair pair(13);
    pair.run();
    for (const Lobby* lobby : {&pair.host, &pair.joiner}) {
        check(lobby->state() == LobbyState::Closed, "closed");
        check(lobby->end() == LobbyEnd::Refused || lobby->end() == LobbyEnd::Disconnected || lobby->end() == LobbyEnd::Left,
              "and says why");
    }
    check(pair.host.end() == LobbyEnd::Refused && pair.host.message().find("different versions") != std::string::npos,
          "the side that reads the greeting first names the version");
}

TEST(leaving_silence_and_a_lost_link_close_the_lobby) {
    {
        Pair pair;
        pair.run();
        pair.joiner.leave();
        pair.run();
        check(pair.host.state() == LobbyState::Closed && pair.host.message().size() > 0, "the host learns the joiner left");
    }
    {
        Pair pair;
        pair.run();
        pair.link.close();
        pair.run();
        check(pair.host.end() == LobbyEnd::Disconnected && pair.joiner.end() == LobbyEnd::Disconnected, "a lost link");
    }
    {
        Pair pair;
        pair.run();
        for (int i = 0; i < 40; ++i) pair.host.update(500);
        check(pair.host.state() == LobbyState::Closed && pair.host.end() == LobbyEnd::TimedOut, "a silent peer is given up");
    }
    {
        // Both running, with long pauses between frames: the pings keep them together.
        Pair pair;
        pair.run();
        pair.run(60, 900);
        check(pair.host.state() == LobbyState::Open && pair.joiner.state() == LobbyState::Open, "pings keep an idle lobby open");
    }
}

TEST(a_lobby_closes_on_what_it_does_not_expect) {
    const std::vector<LobbyMessageType> from_joiner = {LobbyMessageType::Settings, LobbyMessageType::Start, LobbyMessageType::StartAck,
                                                       LobbyMessageType::Greeting};
    for (const LobbyMessageType type : from_joiner) {
        Pair pair;
        pair.run();
        LobbyMessage message = make(type);
        message.revision = 2;
        pair.link.end(1).send(encode_lobby(message));
        pair.host.update(16);
        check(pair.host.state() == LobbyState::Closed && pair.host.end() == LobbyEnd::Failed,
              "the host refuses type " + std::to_string(static_cast<int>(type)));
    }
    Pair pair;
    pair.run();
    auto damaged = encode_lobby(make(LobbyMessageType::Ping));
    damaged.push_back(1);
    pair.link.end(1).send(damaged);
    pair.host.update(16);
    check(pair.host.end() == LobbyEnd::Failed, "a damaged message closes it");
}

TEST(a_started_lobby_hands_on_what_was_not_its_own) {
    LoopbackLink link;
    auto host = std::make_unique<Lobby>(link.end(0), config(true, "Ana"));
    const std::vector<std::uint8_t> early = {1, 2, 3, 4, 5};
    const std::vector<std::uint8_t> late = {9, 9, 9, 9, 9};
    host->update(16);
    link.end(1).send(early);
    host->update(16);
    auto held = host->take_held();
    check(held.size() == 1 && held[0] == early, "kept for the match");

    class Borrowed final : public Transport {
    public:
        explicit Borrowed(Transport& inner) : inner_(inner) {}
        LinkState state() const override { return inner_.state(); }
        bool send(std::span<const std::uint8_t> message) override { return inner_.send(message); }
        bool receive(std::vector<std::uint8_t>& message) override { return inner_.receive(message); }
        void close() override { inner_.close(); }

    private:
        Transport& inner_;
    };
    // What the host's end still has queued for it: its peer's side sent nothing but `late`
    // and a stray lobby ping.
    link.end(1).send(encode_lobby(make(LobbyMessageType::Ping)));
    link.end(1).send(late);
    const auto handed = after_lobby(std::make_unique<Borrowed>(link.end(0)), std::move(held));
    std::vector<std::uint8_t> message;
    check(handed->receive(message) && message == early, "the held message comes first");
    check(handed->receive(message) && message == late, "then the link's, without the lobby's stray one");
    check(!handed->receive(message), "and nothing else");
}
