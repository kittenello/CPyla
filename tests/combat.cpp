#include "core.hpp"

namespace {
const V me(960, 540);
const Script smart{"universal_smart.pyla"};
const Script scripted{"direct.pyla", {}, {"use_super()"}};

bool has(const Decision &d, const string &action) {
    return std::ranges::find(d.actions, action) != d.actions.end();
}

Scene duel(double distance) {
    Scene s;
    s.units = {{"player", me}, {"enemy", me + V(distance, 0)}};
    s.terrain = cv::Mat1b::zeros(360, 640);
    s.playerHealth = .95;
    return s;
}
} // namespace

void combatContracts() {
    const auto cfg = settings("cfg").at("native");
    const auto catalog = load("cfg/brawlers_info.json");
    int mobile = 0, unsafe = 0, close = 0, ranged = 0, throws = 0, leftCover = 0, charged = 0, badStarts = 0;
    for (auto &[name, info] : catalog.items()) {
        const double range = info.at("attack_range"), safe = info.at("safe_range");
        const bool lob = info.at("ignore_walls_for_attacks");
        const bool melee = range <= 256 && safe == 0;
        const auto step = [&](Scene &s, const Script &style = smart) {
            return Brain{}.decide(s, 1, style, name, info, cfg);
        };
        if (info.at("super_type") == "charge" || info.at("super_type") == "dash") {
            ++mobile;
            auto inRange = duel(std::min(.8 * range, .9 * info.at("super_range").get<double>()));
            inRange.super = true;
            if (has(step(inRange), "super") || has(step(inRange, scripted), "super"))
                ++unsafe;
        }
        if (melee) {
            ++close;
            Brain fighter;
            auto s = duel(range + 90);
            s.playerHealth = .25;
            const auto back = fighter.decide(s, 1, smart, name, info, cfg);
            check(back.healing && back.move.x < 0 && back.actions.empty(), "retreat " + name);
            s.playerHealth = .85;
            check(fighter.decide(s, 1.1, smart, name, info, cfg).healing, "recheck health " + name);
            const auto again = fighter.decide(s, 1.2, smart, name, info, cfg);
            check(!again.healing && again.move.x > 90, "reapproach " + name);
        }
        if (range >= 520 && safe > 0 && !lob) {
            ++ranged;
            auto s = duel(.80 * range);
            const auto d = step(s);
            check(std::abs(d.move.x) < 1 && len(d.aim) > 90, "use firing distance " + name);
        }
        if (lob && safe > 0) {
            ++throws;
            auto s = duel(.85 * range);
            cv::rectangle(s.terrain, {351, 160}, {364, 200}, int(Tile::wall), cv::FILLED);
            const auto d = step(s);
            if (!has(d, "attack") || len(d.move) > 1)
                ++leftCover;
        }
        const double charge = info.at("hold_attack");
        if (charge > 0) {
            ++charged;
            auto s = duel(range * .7);
            s.ammoEmpty = true;
            auto empty = step(s);
            if (has(empty, "down") || !empty.waitedForAmmo)
                ++badStarts;
            s.ammoEmpty = false;
            Brain held;
            check(has(held.decide(s, 1, smart, name, info, cfg), "down"), "charge " + name);
            check(held.decide(s, .99 + charge, smart, name, info, cfg).actions.empty(), "hold " + name);
            auto shot = held.decide(s, 1.01 + charge, smart, name, info, cfg);
            check(has(shot, "up") && shot.aim.x > 90 && held.hold < 0, "aim charge " + name);
        }
    }
    std::cout << "Catalog " << catalog.size() << ": melee " << close << ", ranged " << ranged
              << ", unsafe mobility " << unsafe << "/" << mobile << ", left cover " << leftCover << "/"
              << throws << ", empty charge " << badStarts << "/" << charged << '\n';
    check(unsafe == 0 && leftCover == 0 && badStarts == 0 && mobile && throws && charged && close && ranged,
          "catalog behavior");
    const auto &thrower = catalog.at("barley");
    auto s = duel(340);
    cv::rectangle(s.terrain, {353, 206}, {375, 262}, int(Tile::wall), cv::FILLED);
    auto shelter = Brain{}.decide(s, 1, smart, "barley", thrower, cfg);
    check(len(shelter.move) > 1 && !s.blocked(me, me + shelter.move) &&
              s.blocked(me + shelter.move, s.units[1].p, true) && has(shelter, "attack"),
          "move to reachable cover for indirect fire");
    cv::rectangle(s.terrain, {230, 190}, {352, 205}, int(Tile::water), cv::FILLED);
    shelter = Brain{}.decide(s, 1, smart, "barley", thrower, cfg);
    check(!s.blocked(me, me + shelter.move), "do not cross water to reach cover");
    auto jump = duel(500);
    jump.super = true;
    const auto mobileStep = [&] {
        return Brain{}.decide(jump, 1, smart, "elprimo", catalog.at("elprimo"), cfg);
    };
    auto approach = mobileStep();
    check(has(approach, "super") && approach.superAim.x > 90, "directed melee approach");
    jump.playerHealth.reset();
    check(!has(mobileStep(), "super"), "do not commit without health");
    jump.playerHealth = .85;
    jump.units.push_back({"enemy", {1500, 660}});
    check(!has(mobileStep(), "super"), "avoid a second threat");
    jump.units.pop_back();
    jump.terrain.col(428).setTo(int(Tile::water));
    check(!has(mobileStep(), "super"), "do not cross unsafe terrain on a movement super");
    jump.terrain.release();
    check(!has(mobileStep(), "super"), "do not commit without a known corridor");
    Scene simple = duel(210);
    simple.super = true;
    J partial = catalog.at("colt");
    partial.erase("super_type");
    auto conservative = Brain{}.decide(simple, 1, smart, "partial", partial, cfg);
    check(!has(conservative, "super") && has(conservative, "attack"), "unknown super type");
    partial.erase("hold_attack");
    auto missing = Brain{}.decide(simple, 1, smart, "incomplete", partial, cfg);
    check(missing.actions.empty() && len(missing.move) < 1, "incomplete catalog");
    Brain expired;
    auto c = duel(340);
    check(has(expired.decide(c, 1, smart, "angelo", catalog.at("angelo"), cfg), "down"), "begin charge");
    c.units.pop_back();
    check(has(expired.decide(c, 7, smart, "angelo", catalog.at("angelo"), cfg), "cancel_attack") &&
              expired.hold < 0,
          "do not release untargeted expired charge");
    auto pair = duel(315);
    pair.units.push_back({"enemy", me + V(0, 360)});
    pair.units.back().health = .13;
    auto finish = Brain{}.decide(pair, 1, smart, "colt", catalog.at("colt"), cfg);
    check(finish.aim.y > 85, "Prioritize a reachable weakened opponent");
    cv::rectangle(pair.terrain, {308, 225}, {333, 245}, int(Tile::wall), cv::FILLED);
    finish = Brain{}.decide(pair, 1, smart, "colt", catalog.at("colt"), cfg);
    check(finish.aim.x > 85, "A weakened opponent behind cover is not a clean shot");
    auto outnumbered = duel(280);
    outnumbered.units.push_back({"enemy", me + V(240, -100)});
    const auto retreat = Brain{}.decide(outnumbered, 1, smart, "elprimo", catalog.at("elprimo"), cfg);
    check(retreat.move.x < -35 && retreat.reason == "taking cover from multiple enemies",
          "A short-range fighter avoids pushing into two visible foes alone");
    outnumbered.units.push_back({"teammate", me + V(145, 30)});
    const auto backed = Brain{}.decide(outnumbered, 1, smart, "elprimo", catalog.at("elprimo"), cfg);
    check(backed.move.x > 30, "Nearby healthy support lets a short-range fighter approach");
    auto knockout = duel(420);
    knockout.mode = "knockout";
    knockout.units.push_back({"teammate", me + V(-570, 0)});
    const auto regroup = Brain{}.decide(knockout, 1, smart, "elprimo", catalog.at("elprimo"), cfg);
    check(regroup.reason == "regrouping in knockout" && regroup.move.x < 0,
          "Pull back toward the team instead of making an isolated approach in knockout");
    auto gems = duel(230);
    gems.gemGame = gems.gemLead = true;
    gems.units.front().gemCarrier = true;
    const auto escapeWithGems = Brain{}.decide(gems, 1, smart, "colt", catalog.at("colt"), cfg);
    check(escapeWithGems.reason == "falling back with the gem lead" && escapeWithGems.move.y > 60,
          "Protect a winning gem count");
}
