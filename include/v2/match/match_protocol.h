// 匹配结果列出模式和参与者，房间与对局入口据此衔接下一步。
#pragma once
// G1:对决协议的定义，用于交战流程。
// 定义MatchFound推格式，MatchToRoom请求/响应类型。

#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace v2::match {

// ── MatchPlayerInfo ───────────────────────────────────────────────────
// 在 MatchFound推送通知中包含的每个玩家信息。

struct MatchPlayerInfo {
    std::string user_id;
    std::int64_t mmr = 0;
};

// ── MatchFoundPayload ─────────────────────────────────────────────────
// 匹配服务发现匹配时，
// 将 kMatchFoundPush 信息输送给所有匹配的玩家。

struct MatchFoundPayload {
    std::string match_id;
    std::vector<MatchPlayerInfo> players;
    std::string mode; // "1v1","2v2",或"4v4"
    std::string room_id;

    [[nodiscard]] nlohmann::json to_json() const {
        nlohmann::json players_json = nlohmann::json::array();
        for (const auto& p : players) {
            players_json.push_back({{"user_id", p.user_id}, {"mmr", p.mmr}});
        }
        return {
            {"match_id", match_id},
            {"players", std::move(players_json)},
            {"mode", mode},
            {"room_id", room_id},
        };
    }

    [[nodiscard]] std::string to_json_str() const {
        return to_json().dump();
    }

    static MatchFoundPayload from_json(const nlohmann::json& j) {
        MatchFoundPayload p;
        p.match_id = j.value("match_id", "");
        p.mode = j.value("mode", "1v1");
        p.room_id = j.value("room_id", "");
        if (j.contains("players") && j["players"].is_array()) {
            for (const auto& player_j : j["players"]) {
                MatchPlayerInfo info;
                info.user_id = player_j.value("user_id", "");
                info.mmr = player_j.value("mmr", std::int64_t{0});
                p.players.push_back(std::move(info));
            }
        }
        return p;
    }

    static MatchFoundPayload from_json_str(const std::string& json_str) {
        auto j = nlohmann::json::parse(json_str, nullptr, false);
        if (j.is_discarded())
            return {};
        return from_json(j);
    }
};

// ── MatchToRoomRequest ────────────────────────────────────────────────
// 通过匹配服务 (或网关) 发送到房间后端，
// 要求在成功的匹配之后自动创建房间。

struct MatchToRoomRequest {
    std::string match_id;
    std::vector<MatchPlayerInfo> players;
    std::string mode;
    std::string room_id;

    [[nodiscard]] nlohmann::json to_json() const {
        nlohmann::json players_json = nlohmann::json::array();
        for (const auto& p : players) {
            players_json.push_back({{"user_id", p.user_id}, {"mmr", p.mmr}});
        }
        return {
            {"match_id", match_id},
            {"players", std::move(players_json)},
            {"mode", mode},
            {"room_id", room_id},
        };
    }

    [[nodiscard]] std::string to_json_str() const {
        return to_json().dump();
    }

    static MatchToRoomRequest from_json(const nlohmann::json& j) {
        MatchToRoomRequest req;
        req.match_id = j.value("match_id", "");
        req.mode = j.value("mode", "1v1");
        req.room_id = j.value("room_id", "");
        if (j.contains("players") && j["players"].is_array()) {
            for (const auto& player_j : j["players"]) {
                MatchPlayerInfo info;
                info.user_id = player_j.value("user_id", "");
                info.mmr = player_j.value("mmr", std::int64_t{0});
                req.players.push_back(std::move(info));
            }
        }
        return req;
    }

    static MatchToRoomRequest from_json_str(const std::string& json_str) {
        auto j = nlohmann::json::parse(json_str, nullptr, false);
        if (j.is_discarded())
            return {};
        return from_json(j);
    }
};

// ── MatchToRoomResponse ───────────────────────────────────────────────
// 在处理MatchToRoomRequest后，房间背端的响应。

struct MatchToRoomResponse {
    bool success = false;
    std::string room_id;
    std::string error_message;

    [[nodiscard]] nlohmann::json to_json() const {
        return {
            {"success", success},
            {"room_id", room_id},
            {"error_message", error_message},
        };
    }

    [[nodiscard]] std::string to_json_str() const {
        return to_json().dump();
    }

    static MatchToRoomResponse from_json(const nlohmann::json& j) {
        MatchToRoomResponse resp;
        resp.success = j.value("success", false);
        resp.room_id = j.value("room_id", "");
        resp.error_message = j.value("error_message", "");
        return resp;
    }

    static MatchToRoomResponse from_json_str(const std::string& json_str) {
        auto j = nlohmann::json::parse(json_str, nullptr, false);
        if (j.is_discarded())
            return {};
        return from_json(j);
    }
};

// ── MatchTimeoutPayload ───────────────────────────────────────────────
// 在玩家的交友请求结束时发送。

struct MatchTimeoutPayload {
    std::string user_id;
    std::string mode;
    std::string reason;

    [[nodiscard]] nlohmann::json to_json() const {
        return {
            {"user_id", user_id},
            {"mode", mode},
            {"reason", reason},
        };
    }

    static MatchTimeoutPayload from_json(const nlohmann::json& j) {
        return {
            .user_id = j.value("user_id", ""),
            .mode = j.value("mode", "1v1"),
            .reason = j.value("reason", "timeout"),
        };
    }
};

} // namespace v2::match
