// 同一用例验证 SDK 的登录、房间、对局、重连、匹配和排行操作。
// SDK Full Business Flow Client
// Runs complete lifecycle against a running gateway server.
//
// Flow: connect → login → match → room → battle → leaderboard → reconnect
//       + auto match → room → battle flow

#include "boost_gateway/sdk/sdk_client.h"

#include <nlohmann/json.hpp>

#include <charconv>
#include <chrono>
#include <fstream>
#include <iostream>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

namespace sdk = boost_gateway::sdk;
using namespace std::chrono_literals;

constexpr auto kRequestTimeout = 15s;

#define CHECK(expr, msg)                                                                           \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            std::cerr << "FAIL: " << msg << std::endl;                                             \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

/// Wait for a match to be found by polling match_status.
/// Returns the match_id on success, empty string on timeout.
static std::string wait_for_match_found(sdk::SdkClient& client, const std::string& user_id,
                                        const std::string& mode,
                                        std::chrono::milliseconds timeout = 15s) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        auto status = client.match_status(user_id, mode, kRequestTimeout);
        if (status.ok) {
            // Parse response to check if matched
            if (status.response_body.find("\"matched\":true") != std::string::npos) {
                // Extract match_id
                auto match_pos = status.response_body.find("\"match_id\":\"");
                if (match_pos != std::string::npos) {
                    auto start = match_pos + 12; // length of "match_id":"\"
                    auto end = status.response_body.find("\"", start);
                    if (end != std::string::npos) {
                        return status.response_body.substr(start, end - start);
                    }
                }
                return "matched_unknown";
            }
        }
        std::this_thread::sleep_for(200ms);
    }
    return {}; // timeout
}

static std::optional<std::string> read_token(const char* path) {
    std::ifstream file(path);
    std::string token;
    std::string extra;
    if (!(file >> token) || (file >> extra) || !file.eof() || file.bad() ||
        token.find('|') != std::string::npos) {
        return std::nullopt;
    }
    return token;
}

static bool login_as(sdk::SdkClient& client, const std::string& user_id, const std::string& token) {
    const auto login = client.login(user_id, token, kRequestTimeout);
    // SDK 的 user_id 来自请求参数，验收以 Gateway 的登录响应正文核对身份。
    return login.ok && login.error_code == 0 && login.error_message == "login_ok:" + user_id;
}

static bool rank_matches(const sdk::LeaderboardQueryResult& rank, const std::string& user_id) {
    if (!rank.ok)
        return false;
    const auto body = nlohmann::json::parse(rank.response_body, nullptr, false);
    const auto found = body.find("user_id");
    return found != body.end() && *found == user_id;
}

int main(int argc, char* argv[]) {
    const auto usage = [] {
        std::cerr << "Usage: sdk_full_flow_client [host] [port]\n"
                  << "       sdk_full_flow_client host port --external-auth"
                     " alice_id alice_token_file bob_id bob_token_file\n";
    };
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        usage();
        return 0;
    }
    const bool external_auth = argc == 8 && std::string_view(argv[3]) == "--external-auth";
    if (argc > 3 && !external_auth) {
        usage();
        return 2;
    }
    const std::string host = argc > 1 ? argv[1] : "127.0.0.1";
    std::uint16_t port = 9201;
    if (argc > 2) {
        const std::string_view value(argv[2]);
        const auto end = value.data() + value.size();
        const auto parsed = std::from_chars(value.data(), end, port);
        if (parsed.ec != std::errc{} || parsed.ptr != end || port == 0) {
            std::cerr << "Port must be an integer from 1 to 65535.\n";
            return 2;
        }
    }

    std::cout << "=== GatewayTerminalCpp SDK Full Flow Test ===" << std::endl;
    std::cout << "Target: " << host << ":" << port << std::endl;

    const auto run_id = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto run_suffix = std::to_string(run_id);
    const std::string alice_id = external_auth ? argv[4] : "alice_" + run_suffix;
    const std::string bob_id = external_auth ? argv[6] : "bob_" + run_suffix;
    if (alice_id.empty() || bob_id.empty() || alice_id == bob_id ||
        alice_id.find('|') != std::string::npos || bob_id.find('|') != std::string::npos) {
        std::cerr << "Provide two distinct, non-empty user IDs without the login delimiter.\n";
        return 2;
    }
    const auto alice_token =
        external_auth ? read_token(argv[5]) : std::optional{"token:" + alice_id};
    const auto bob_token = external_auth ? read_token(argv[7]) : std::optional{"token:" + bob_id};
    if (!alice_token || !bob_token) {
        std::cerr << "Each token file must contain exactly one readable token.\n";
        return 2;
    }
    const auto room_id = "sdk_test_room_" + std::to_string(run_id);
    const auto reconnect_room_id = "reconnect_room_" + std::to_string(run_id);
    const auto base_score = 9'000'000'000'000LL + static_cast<long long>(run_id % 1'000'000);
    const auto alice_score = base_score;
    const auto bob_score = base_score + 100;

    std::mutex push_mutex;
    std::vector<sdk::PushMessage> pushes;
    sdk::SdkClient alice, bob;
    auto on_push = [&](const sdk::PushMessage& push) {
        std::lock_guard<std::mutex> lock(push_mutex);
        pushes.push_back(push);
        std::cout << "  [PUSH #" << pushes.size() << "] msg_id=" << push.message_id
                  << " body=" << push.body << std::endl;
    };
    alice.on_push(on_push);
    bob.on_push(on_push);

    // 1. CONNECT
    CHECK(alice.connect(host, port, kRequestTimeout), "Alice connect failed");
    CHECK(bob.connect(host, port, kRequestTimeout), "Bob connect failed");
    std::cout << "  Both connected." << std::endl;

    // 2. LOGIN
    CHECK(login_as(alice, alice_id, *alice_token), "Alice login failed or returned another user");
    std::cout << "  Alice logged in as: " << alice_id << std::endl;
    CHECK(login_as(bob, bob_id, *bob_token), "Bob login failed or returned another user");
    std::cout << "  Bob logged in as: " << bob_id << std::endl;

    // 3. ECHO TEST
    auto echo = alice.echo("Hello from SDK!", kRequestTimeout);
    CHECK(echo.ok, "Echo failed");
    std::cout << "  Echo: " << echo.echo_body << std::endl;

    // 4. MATCHMAKING (manual join/status/leave)
    auto alice_match_join = alice.match_join(alice_id, 1200, "1v1", kRequestTimeout);
    CHECK(alice_match_join.ok, "Alice match join: " + alice_match_join.error_message);
    CHECK(alice_match_join.response_body.find("\"queued\":true") != std::string::npos,
          "Alice match join missing queued=true: " + alice_match_join.response_body);
    auto alice_match_status = alice.match_status(alice_id, "1v1", kRequestTimeout);
    CHECK(alice_match_status.ok, "Alice match status: " + alice_match_status.error_message);
    CHECK(alice_match_status.response_body.find("\"matched\":false") != std::string::npos ||
              alice_match_status.response_body.find("\"matched\":true") != std::string::npos,
          "Alice match status missing matched field: " + alice_match_status.response_body);

    auto bob_match_join = bob.match_join(bob_id, 1210, "1v1", kRequestTimeout);
    CHECK(bob_match_join.ok, "Bob match join: " + bob_match_join.error_message);
    std::this_thread::sleep_for(1200ms);
    auto bob_match_status = bob.match_status(bob_id, "1v1", kRequestTimeout);
    CHECK(bob_match_status.ok, "Bob match status: " + bob_match_status.error_message);
    auto bob_match_leave = bob.match_leave(bob_id, "1v1", kRequestTimeout);
    CHECK(bob_match_leave.ok, "Bob match leave: " + bob_match_leave.error_message);
    std::cout << "  Match join/status/leave OK." << std::endl;

    // 5. MATCHMAKING → AUTO BATTLE (fully automatic flow)

    // Both players join the match queue
    auto a_join = alice.match_join(alice_id, 1500, "1v1", kRequestTimeout);
    CHECK(a_join.ok, "Alice auto-match join: " + a_join.error_message);
    std::cout << "  Alice joined match queue." << std::endl;

    auto b_join = bob.match_join(bob_id, 1400, "1v1", kRequestTimeout);
    CHECK(b_join.ok, "Bob auto-match join: " + b_join.error_message);
    std::cout << "  Bob joined match queue." << std::endl;

    // Wait for match found by polling (server-side auto room creation
    // is not yet deployed, so the client drives the flow)
    std::cout << "  Waiting for match..." << std::endl;
    auto match_id = wait_for_match_found(alice, alice_id, "1v1", 20s);
    CHECK(!match_id.empty(), "Match was not found within timeout");
    std::cout << "  Match found: " << match_id << std::endl;

    // Auto-create room from match
    const auto auto_room_id = "auto_room_" + match_id;
    auto create = alice.create_room(auto_room_id, kRequestTimeout);
    CHECK(create.ok, "Auto room create: " + create.error_message);
    std::cout << "  Room auto-created: " << auto_room_id << std::endl;

    // Bob auto-joins the room
    auto join = bob.join_room(auto_room_id, kRequestTimeout);
    CHECK(join.ok, "Bob auto-join room: " + join.error_message);
    std::cout << "  Bob auto-joined room." << std::endl;

    // Both ready up
    CHECK(alice.set_ready(true, kRequestTimeout).ok, "Alice auto-ready failed");
    CHECK(bob.set_ready(true, kRequestTimeout).ok, "Bob auto-ready failed");
    std::cout << "  Both auto-ready." << std::endl;

    // Alice starts battle
    auto battle = alice.start_battle(auto_room_id, kRequestTimeout);
    CHECK(battle.ok, "Auto start battle: " + battle.error_message);
    std::cout << "  Battle auto-started." << std::endl;

    // Send some battle inputs
    std::this_thread::sleep_for(200ms);
    auto move1 = alice.send_battle_input("move:10,20", kRequestTimeout);
    CHECK(move1.ok, "Alice auto-move rejected: " + move1.error_message);
    auto move2 = bob.send_battle_input("move:30,40", kRequestTimeout);
    CHECK(move2.ok, "Bob auto-move rejected: " + move2.error_message);
    std::cout << "  Battle inputs sent." << std::endl;

    // Finish battle
    auto finish = alice.send_battle_input("finish:surrender", kRequestTimeout);
    CHECK(finish.ok, "Auto surrender rejected: " + finish.error_message);
    std::cout << "  Battle finished (surrender)." << std::endl;

    // Leave the auto room
    CHECK(alice.leave_room(auto_room_id, kRequestTimeout).ok, "Alice auto leave room failed");
    CHECK(bob.leave_room(auto_room_id, kRequestTimeout).ok, "Bob auto leave room failed");
    std::cout << "  Auto match → battle flow complete." << std::endl;

    // 6. CREATE ROOM (manual)
    auto create_manual = alice.create_room(room_id, kRequestTimeout);
    CHECK(create_manual.ok, "Create room: " + create_manual.error_message);
    std::cout << "  Room created: " << create_manual.room_id << std::endl;

    // 7. JOIN ROOM
    auto join_manual = bob.join_room(room_id, kRequestTimeout);
    CHECK(join_manual.ok, "Join room: " + join_manual.error_message);
    std::cout << "  Bob joined: " << join_manual.room_id << std::endl;

    // 8. READY
    CHECK(alice.set_ready(true, kRequestTimeout).ok, "Alice ready failed");
    CHECK(bob.set_ready(true, kRequestTimeout).ok, "Bob ready failed");
    std::cout << "  Both ready." << std::endl;

    // 9. START BATTLE
    auto battle_manual = alice.start_battle(room_id, kRequestTimeout);
    CHECK(battle_manual.ok, "Start battle: " + battle_manual.error_message);
    CHECK(battle_manual.error_message.find("battle_started") != std::string::npos,
          "Start battle response missing battle_started: " + battle_manual.error_message);
    std::cout << "  Battle started: " << battle_manual.error_message << std::endl;

    // Drain battle state pushes
    std::this_thread::sleep_for(200ms);

    // 10. BATTLE INPUT
    // 首帧前断开，重登后用空对局 ID 让网关从恢复的房间定位对局，再验证输入。
    bob.disconnect();
    CHECK(bob.connect(host, port, kRequestTimeout), "Battle reconnect failed");
    CHECK(login_as(bob, bob_id, *bob_token), "Battle relogin failed or returned another user");
    const auto resumed = bob.battle_state("", kRequestTimeout);
    CHECK(resumed.ok, "Battle snapshot after reconnect failed: " + resumed.error_message);
    CHECK(!battle_manual.battle_id.empty() &&
              resumed.response_body.find("\"battle_id\":\"" + battle_manual.battle_id + "\"") !=
                  std::string::npos &&
              resumed.response_body.find("\"is_resume\":true") != std::string::npos &&
              resumed.response_body.find("\"snapshot\":{") != std::string::npos,
          "Reconnect returned a different battle or no snapshot");
    const auto resumed_input = bob.send_battle_input("move:61,61", kRequestTimeout);
    CHECK(resumed_input.ok, "Battle input after reconnect failed: " + resumed_input.error_message);

    auto move1_manual = alice.send_battle_input("move:50,50", kRequestTimeout);
    CHECK(move1_manual.ok, "Alice move rejected: " + move1_manual.error_message);
    std::cout << "  Alice move: accepted" << std::endl;

    // 11. FINISH BATTLE
    auto finish_manual = alice.send_battle_input("finish:surrender", kRequestTimeout);
    CHECK(finish_manual.ok, "Surrender rejected: " + finish_manual.error_message);
    CHECK(finish_manual.error_message.find("battle_end_accepted:surrender") != std::string::npos,
          "Surrender response missing battle_end_accepted:surrender: " +
              finish_manual.error_message);
    std::cout << "  Surrender: accepted" << std::endl;

    auto saw_push = [&](const std::string& fragment) {
        std::lock_guard<std::mutex> lock(push_mutex);
        for (const auto& push : pushes) {
            if (push.body.find(fragment) != std::string::npos)
                return true;
        }
        return false;
    };

    auto after_finish = bob.send_battle_input("move:70,70", kRequestTimeout);
    CHECK(!after_finish.ok, "Battle input after finish should be rejected");
    CHECK(after_finish.error_message.find("battle_not_started") != std::string::npos ||
              after_finish.error_message.find("BattleNotStarted") != std::string::npos ||
              after_finish.error_message.find("instance_not_active") != std::string::npos ||
              after_finish.error_message.find("finished") != std::string::npos,
          "Unexpected after-finish rejection body: " + after_finish.error_message);
    std::cout << "  After-finish input rejected as expected: " << after_finish.error_message
              << std::endl;

    const auto saw_started =
        saw_push("battle_state:kind=started") || saw_push("\"kind\":\"started\"") ||
        battle_manual.error_message.find("battle_started") != std::string::npos;
    const auto saw_finished =
        saw_push("battle_state:kind=settlement") || saw_push("battle_state:kind=finished") ||
        saw_push("\"kind\":\"battle_finished\"") ||
        finish_manual.error_message.find("battle_end_accepted") != std::string::npos;
    const auto saw_reason = saw_push("reason=surrender") || saw_push("\"reason\":\"surrender\"") ||
                            saw_push("\"reason\":\"user_requested\"") ||
                            finish_manual.error_message.find("surrender") != std::string::npos;
    CHECK(saw_started, "Missing battle started evidence");
    CHECK(saw_finished, "Missing battle finished evidence");
    CHECK(saw_reason, "Missing finish reason evidence");

    // 12. LEADERBOARD
    auto top = alice.leaderboard_top(20, kRequestTimeout);
    CHECK(top.ok, "Leaderboard top: " + top.error_message);
    CHECK(top.response_body.find("\"entries\"") != std::string::npos,
          "Leaderboard top missing entries: " + top.response_body);

    auto wait_for_rank = [&](const std::string& user_id) {
        sdk::LeaderboardQueryResult latest;
        const auto deadline = std::chrono::steady_clock::now() + kRequestTimeout;
        while (std::chrono::steady_clock::now() < deadline) {
            latest = alice.leaderboard_rank(user_id, kRequestTimeout);
            if (rank_matches(latest, user_id)) {
                return latest;
            }
            std::this_thread::sleep_for(100ms);
        }
        return latest;
    };

    auto alice_submit = alice.leaderboard_submit(alice_id, "Alice", alice_score, kRequestTimeout);
    CHECK(alice_submit.ok, "Manual Alice leaderboard submit: " + alice_submit.error_message);
    auto bob_submit = bob.leaderboard_submit(bob_id, "Bob", bob_score, kRequestTimeout);
    CHECK(bob_submit.ok, "Manual Bob leaderboard submit: " + bob_submit.error_message);
    std::cout << "  Manual leaderboard submit path OK." << std::endl;

    auto rank = wait_for_rank(alice_id);
    CHECK(rank.ok, "Leaderboard rank Alice: " + rank.error_message);
    CHECK(rank_matches(rank, alice_id), "Leaderboard rank missing Alice: " + rank.response_body);
    auto bob_rank = wait_for_rank(bob_id);
    CHECK(bob_rank.ok, "Leaderboard rank Bob: " + bob_rank.error_message);
    CHECK(rank_matches(bob_rank, bob_id),
          "Leaderboard rank missing Bob: " + bob_rank.response_body);
    std::cout << "  Leaderboard rank query path OK." << std::endl;

    // 13. LEAVE ROOM
    CHECK(alice.leave_room(room_id, kRequestTimeout).ok, "Alice leave failed");
    CHECK(bob.leave_room(room_id, kRequestTimeout).ok, "Bob leave failed");
    std::cout << "  Both left room." << std::endl;

    // 14. RECONNECT TEST
    CHECK(alice.create_room(reconnect_room_id, kRequestTimeout).ok, "Create reconnect room failed");
    alice.disconnect();
    std::cout << "  Disconnected. Reconnecting..." << std::endl;
    CHECK(alice.connect(host, port, kRequestTimeout), "Reconnect failed");
    CHECK(login_as(alice, alice_id, *alice_token), "Relogin failed or returned another user");
    std::cout << "  Relogin: OK" << std::endl;

    // CLEANUP
    // alice.leave_room(reconnect_room_id, kRequestTimeout);
    alice.disconnect();
    bob.disconnect();

    std::cout << "\n=== ALL TESTS PASSED ===" << std::endl;
    std::cout << "Push messages received: " << pushes.size() << std::endl;
    return 0;
}
