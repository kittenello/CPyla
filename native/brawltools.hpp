#pragma once
#include "common.hpp"

namespace brawltools {
inline string tag(string value) {
    if (value.starts_with('#'))
        value.erase(0, 1);
    if (value.empty())
        return {};
    for (auto &ch : value)
        if (ch >= 'a' && ch <= 'z')
            ch -= 'a' - 'A';
    check(value.size() >= 3 && value.size() <= 15 && value.find_first_not_of("0289PYLQGRJCUV") == string::npos,
          "Invalid Brawl Stars player tag");
    return "#" + value;
}

inline J profile(const J &payload, const string &expected, const J &catalog) {
    check(!expected.empty() && tag(payload.at("tag")) == expected, "Unexpected BrawlTools player");
    const auto &data = payload.at("data");
    const auto &brawlers = data.at("brawlers");
    check(data.at("name").is_string() && brawlers.is_array(), "Missing BrawlTools data");
    J stats = J::object();
    for (const auto &b : brawlers) {
        string key;
        for (char ch : b.at("name").get_ref<const string &>()) {
            if (ch >= 'A' && ch <= 'Z')
                ch += 'a' - 'A';
            if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9'))
                key += ch;
        }
        if (!catalog.contains(key))
            continue;
        J values = J::object();
        for (const auto &[source, field] : {std::pair{"trophies", "trophies"}, {"winStreak", "win_streak"},
                                            {"power", "power_level"}}) {
            if (b.contains(source) && b.at(source).is_number_integer() && b.at(source) >= 0 &&
                b.at(source) <= 10000000)
                values[field] = b.at(source);
        }
        if (values.contains("trophies"))
            stats[key] = std::move(values);
    }
    check(!stats.empty(), "No matching BrawlTools brawlers");
    return {{"ok", true}, {"player_tag", expected}, {"player_name", data.at("name")}, {"stats", std::move(stats)}};
}

inline void syncQueue(J &queue, const J &stats) {
    for (auto &item : queue) {
        const auto &name = item.at("brawler").get_ref<const string &>();
        if (!stats.contains(name))
            continue;
        const auto &values = stats.at(name);
        item["trophies"] = values.at("trophies");
        if (values.contains("win_streak")) {
            item["win_streak"] = values.at("win_streak");
            item.erase("win_streak_below_two");
        }
    }
}
}
