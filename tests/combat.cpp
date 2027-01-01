#include "core.hpp"
#include "duplicates.hpp"
#include "tactics.hpp"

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

static void targetingContracts(const J &cfg, const J &catalog, const J &full) {
    {
        auto scene = duel(420);
        scene.mode = "duo_showdown";
        scene.units[1].kind = "teammate";
        cv::rectangle(scene.terrain, {346, 138}, {379, 213}, int(Tile::wall), cv::FILLED);
        auto approach = Brain{}.decide(scene, 1., smart, "tara", catalog.at("tara"), cfg);
        check(approach.reason == "going around obstacle" && std::abs(approach.move.y) > 80 &&
                  !scene.blocked(me, me + approach.move),
              "route to the partner beyond a thick wall");
        cv::rectangle(scene.terrain, {265, 148}, {286, 233}, int(Tile::wall), cv::FILLED);
        Brain brain;
        auto step = [&](double t, bool contact) {
            auto view = scene;
            if (contact)
                view.units.push_back({"enemy", {445, 540}});
            return brain.decide(view, t, smart, "tara", catalog.at("tara"), cfg);
        };
        const auto initial = step(1., false);
        for (int i = 1; i <= 4; ++i) {
            const auto follow = step(1. + .16 * i, i % 2);
            check(follow.move.dot(initial.move) > 0 && !scene.blocked(me, me + follow.move),
                  "Keep the safe partner route through isolated contacts behind another wall");
        }
        step(1.8, true);
        check(step(1.96, true).reason != "going around obstacle", "React to a sustained flank contact");
    }
    {
        Brain brain;
        auto scene = duel(-820);
        scene.mode = "trio_showdown";
        scene.units.push_back({"teammate", me + V(320, 0)});
        brain.headingAt = .94;
        brain.heading = {1, 0};
        const auto first = brain.decide(scene, 1., smart, "tara", catalog.at("tara"), cfg);
        check(first.target == 0 && first.move.x > 0, "ignore a distant flash behind the team");
        const auto confirmed = brain.decide(scene, 1.16, smart, "tara", catalog.at("tara"), cfg);
        check(confirmed.target != 0, "allow a sustained contact behind the team");
    }
    {
        auto scene = duel(125);
        scene.mode = "solo_showdown";
        scene.playerHealth = .23;
        Brain brain;
        const auto flee = [&](double t) {
            return brain.decide(scene, t, smart, "gene", catalog.at("gene"), cfg);
        };
        auto fire = flee(1.);
        check(has(fire, "attack") && !fire.protectAttack && fire.aim.x > 90 && fire.move.x < -50,
              "return fire while retreating from a close pursuer");
        check(!has(flee(1.15), "attack"), "space defensive shots");
        scene.ammoEmpty = true;
        check(!has(flee(1.6), "attack"), "do not return fire with empty ammo");
        scene.ammoEmpty = false;
        scene.units[1].bubble = true;
        check(!has(flee(1.7), "attack"), "wait out a protected pursuer");
        scene.units[1].bubble = false;
        cv::rectangle(scene.terrain, {333, 165}, {343, 195}, int(Tile::wall), cv::FILLED);
        check(!has(flee(1.8), "attack"), "heal behind a wall instead of shooting");
    }
    {
        Brain brain;
        const auto flee = [&](double t, double y, bool blocked) {
            auto scene = duel(150);
            scene.playerHealth = .12;
            scene.mode = "solo_showdown";
            scene.units[1].p.y += y;
            scene.units.push_back({"enemy", me + V(-150, y)});
            if (blocked)
                cv::rectangle(scene.terrain, {200, 125}, {440, 168}, int(Tile::wall), cv::FILLED);
            return brain.decide(scene, t, smart, "gene", catalog.at("gene"), cfg);
        };
        check(flee(1., 16., false).move.y < -50, "escape across the gap between two threats");
        brain.suspend(1.05, true);
        check(flee(1.13, -9., false).move.y < -50, "keep retreating across small changes in enemy positions");
        check(flee(1.2, -9., true).move.y > 50, "reverse retreat immediately when the way closes");
    }
    {
        auto scene = duel(300);
        scene.mode = "trio_showdown";
        auto &enemy = scene.units[1];
        enemy.id = 2;
        enemy.reach = 100;
        BattleStrategy model;
        Decision d;
        model.observe(scene, scene.units[0], {}, 1., 546, d);
        d.role = "flank";
        model.focus = enemy.id;
        model.plannedAt = .75;
        model.plan = "flank";
        model.plannedMove = {0, -90};
        model.evaluate(scene, scene.units[0], enemy, 546, 1., false, CombatForecast{}, d);
        check(model.plannedMove.y < 0, "keep a recent flank when both sides are equally safe");
    }
    {
        auto scene = duel(120);
        scene.mode = "duo_showdown";
        scene.units[1].confidence = .98;
        scene.units.push_back({"teammate", me + V(0, 250)});
        cv::rectangle(scene.terrain, {350, 168}, {385, 192}, int(Tile::bush), cv::FILLED);
        Brain brain;
        const auto play = [&](Brain &bot, double t) {
            return bot.decide(scene, t, smart, "gene", catalog.at("gene"), cfg);
        };
        play(brain, 1.);
        scene.units.erase(scene.units.begin() + 1);
        auto blocked = brain;
        auto late = brain;
        auto rapid = brain;
        auto distant = brain;
        auto visible = brain;
        scene.units.push_back({"enemy", me + V(0, 650)});
        check(play(distant, 1.26).bushShot, "a distant opponent cannot suppress a close bush shot");
        scene.units.back().p = me + V(0, 180);
        auto direct = play(visible, 1.26);
        check(!direct.bushShot && has(direct, "attack") && direct.aim.y > 90,
              "prefer a visible opponent in range over a remembered one");
        scene.units.pop_back();
        for (int i = 1; i <= 7; ++i)
            check(!has(play(rapid, 1. + i * .03), "attack"), "wait for the bush shot interval");
        check(has(play(rapid, 1.26), "attack"), "retain the same bush shot at high frame rates");
        auto shot = play(brain, 1.26);
        check(shot.bushShot && has(shot, "attack") && shot.aim.x > 90 && !has(play(brain, 1.31), "attack"),
              "fire once at a nearby bush entry even with a teammate");
        Controls controls{full.at("buttons")};
        controls.apply(shot, 1.26);
        int releases = 0;
        controls.flush(1.31, [&](const Event &e) {
            if (e.bushShot && e.pointer == 2 && e.action == 1)
                ++releases;
        });
        check(releases == 1, "tag only the actual release of a bush shot");
        check(!has(play(late, 1.45), "attack"), "ignore stale bush contact");
        cv::rectangle(scene.terrain, {333, 165}, {343, 195}, int(Tile::wall), cv::FILLED);
        check(!has(play(blocked, 1.26), "attack"), "avoid firing through walls into bushes");
    }
    {
        auto scene = duel(95);
        scene.mode = "duo_showdown";
        scene.units[1].confidence = .95;
        scene.units[1].predictable = true;
        scene.units[1].velocity = {0, 350};
        scene.units.push_back({"enemy", me + V(0, 205)});
        scene.units.back().health = .1;
        scene.units.push_back({"teammate", me + V(0, 320)});
        scene.units.back().health = .2;
        auto fire = Brain{}.decide(scene, 1., smart, "gene", catalog.at("gene"), cfg);
        check(has(fire, "attack") && fire.aim.x > 90, "shoot a close threat before assisting a distant ally");
        cv::rectangle(scene.terrain, {333, 165}, {343, 195}, int(Tile::wall), cv::FILLED);
        auto blocked = Brain{}.decide(scene, 2., smart, "gene", catalog.at("gene"), cfg);
        check(blocked.aim.x < 40, "do not force a close shot through cover");
    }
    {
        auto solo = duel(400);
        solo.units.resize(1);
        solo.mode = "solo_showdown";
        solo.remaining = 7;
        cv::rectangle(solo.terrain, {0, 0}, {639, 104}, int(Tile::gas), cv::FILLED);
        Brain brain;
        auto move = [&](double t) {
            Scene copy = solo;
            copy.terrain = solo.terrain.clone();
            return brain.decide(copy, t, smart, "gene", catalog.at("gene"), cfg).move;
        };
        auto first = move(1.);
        check(first.y > 60, "move away from distant gas on open ground");
        solo.gas = {1, .2};
        check(first.dot(move(1.25)) > 9000, "avoid changing course for small changes in gas");
        cv::rectangle(solo.terrain, {296, 199}, {344, 216}, int(Tile::wall), cv::FILLED);
        const auto turn = move(1.4);
        check(len(turn) > 1 && !solo.blocked(me, me + turn), "abandon a blocked direction");
        brain = {};
        solo.gas = {};
        solo.terrain.rowRange(105, 360).setTo(0);
        cv::rectangle(solo.terrain, {308, 167}, {334, 196}, int(Tile::bush), cv::FILLED);
        check(len(move(2.)) < 1 && len(move(2.5)) < 1 && len(move(3.)) < 1 && move(3.3).y > 50,
              "leave cover after a short wait");
        brain = {};
        cv::rectangle(solo.terrain, {0, 0}, {639, 143}, int(Tile::gas), cv::FILLED);
        solo.gas = {0, 1};
        check(move(4.).y > 60, "do not wait in a bush near gas");
    }
    {
        auto scene = duel(690);
        scene.units[1].id = 4;
        BattleStrategy strategy;
        strategy.plan = "hold";
        strategy.routes = 2;
        strategy.contacts[4].seen = 1.;
        Decision d;
        d.move = {100, 0};
        d.reason = "closing on target";
        strategy.move(scene, scene.units[0], &scene.units[1], nullptr, 500, 1., d);
        check(std::abs(d.move.y) > 70 && !scene.blocked(me, me + d.move),
              "sidestep rather than stand exposed outside range");
    }
    {
        auto scene = duel(260);
        scene.units[1].id = 4;
        scene.mode = "solo_showdown";
        cv::rectangle(scene.terrain, {360, 174}, {365, 186}, int(Tile::wall), cv::FILLED);
        BattleStrategy model;
        model.plan = "flank";
        model.plannedMove = {0, 90};
        model.routes = 4;
        model.contacts[4].seen = 1.;
        Decision d;
        d.move = {0, 90};
        d.reason = "blocked firing line";
        model.move(scene, scene.units[0], &scene.units[1], nullptr, 362, 1., d);
        check(d.move.y > 0 && d.strategy != "switch", "skip the reverse feint beside a close enemy");
        scene.units[1].kind = "power_cube";
        auto pickup = Brain{}.decide(scene, 1., smart, "gene", catalog.at("gene"), cfg);
        check(pickup.move.x > 40 && !scene.blocked(me, me + pickup.move) &&
                  !scene.blocked(me + pickup.move, scene.units[1].p),
              "take a short clear detour around cover for a nearby cube");
        cv::rectangle(scene.terrain, {356, 137}, {366, 223}, int(Tile::wall), cv::FILLED);
        auto around = Brain{}.decide(scene, 1., smart, "gene", catalog.at("gene"), cfg);
        check(around.reason == "going around obstacle" && std::abs(around.move.y) > 90 &&
                  !scene.blocked(me, me + around.move), "route around a long wall to an uncontested cube");
        for (auto mode : {"duo_showdown", "trio_showdown"}) {
            auto squad = scene;
            squad.mode = mode;
            squad.units.push_back({"teammate", me + V(0, 80)});
            const auto follow = Brain{}.decide(squad, 1., smart, "tara", catalog.at("tara"), cfg);
            check(follow.reason == "going around obstacle" && std::abs(follow.move.y) > 90,
                  "take the detour to an unclaimed team cube");
            if (squad.mode == "trio_showdown") {
                squad.units.push_back({"teammate", me + V(245, 0)});
                auto cover = Brain{}.decide(squad, 1., smart, "tara", catalog.at("tara"), cfg);
                check(cover.reason == "covering teammate pickup", "recognize the second trio collector");
            }
        }
        cv::circle(scene.terrain, {407, 180}, 30, int(Tile::gas), cv::FILLED);
        auto unsafe = Brain{}.decide(scene, 1., smart, "gene", catalog.at("gene"), cfg);
        check(unsafe.reason != "routing around walls for a power cube" && unsafe.move.x <= 0,
              "abandon a cube swallowed by gas");
    }
    {
        auto scene = duel(390);
        auto &foe = scene.units[1];
        foe.id = 2;
        foe.reach = 360;
        CombatForecast model;
        Decision d;
        d.move = {0, 100};
        for (int i = 0; i < 6; ++i)
            model.observe(scene, scene.units[0], 1. + i * .1, d);
        model.choose(scene, scene.units[0], foe, 540, 1.5, d);
        check(d.reason == "baiting a shot" && d.move.x > 0, "feint near known range");
        foe.lastVolley = 1.6;
        model.observe(scene, scene.units[0], 1.6, d);
        model.choose(scene, scene.units[0], foe, 540, 1.6, d);
        check(d.reason == "withdrawing after feint" && d.move.x < 0, "withdraw on volley");
        foe.velocity = {-190, 0};
        for (int i = 0; i < 4; ++i)
            model.observe(scene, scene.units[0], 1.7 + i * .1, d);
        model.choose(scene, scene.units[0], foe, 540, 2., d);
        check(d.enemyStyle == "aggressive", "consistent closing pressure");
        foe.velocity = {190, 0};
        for (int i = 0; i < 6; ++i)
            model.observe(scene, scene.units[0], 2.1 + i * .1, d);
        model.choose(scene, scene.units[0], foe, 540, 2.6, d);
        check(d.enemyStyle == "passive", "opponent switches to retreat");
        foe.velocity = {};
        for (int i = 0; i < 3; ++i) {
            double t = 2.7 + .3 * i;
            model.observe(scene, scene.units[0], t, d);
            model.fired(foe, me, t);
            foe.velocity = {0, 170};
            model.observe(scene, scene.units[0], t + .16, d);
            foe.velocity = {};
        }
        check(model.correction(foe, .32) > 10, "learn repeated lateral dodges after shots");
        model.observe(scene, scene.units[0], 4.3, d);
        check(model.correction(foe, .32) == 0, "forget expired opponent");
    }
    {
        auto scene = duel(480);
        scene.units.push_back({"enemy", {1430, 655}});
        scene.units[1].id = 2;
        scene.units[2].id = 3;
        CombatForecast model;
        Decision d;
        d.move = {100, 0};
        for (int i = 0; i < 5; ++i)
            model.observe(scene, scene.units[0], 1. + i * .1, d);
        model.choose(scene, scene.units[0], scene.units[1], 546, 1.4, d);
        check(d.pathsEvaluated == 9 && d.predictedAttackers == 2 && d.move.x < 50 &&
                  !scene.blocked(me, me + d.move),
              "avoid projected crossfire");
        auto committed = model;
        auto next = d;
        next.move = {100, 4};
        committed.observe(scene, scene.units[0], 1.48, next);
        committed.choose(scene, scene.units[0], scene.units[1], 546, 1.48, next);
        check(d.move.dot(next.move) > 0, "keep evasion direction across slight aim changes");
        auto obstructed = scene;
        obstructed.terrain = scene.terrain.clone();
        const auto stop = (me + norm(next.move, 55)) / 3;
        cv::circle(obstructed.terrain, {cvRound(stop.x), cvRound(stop.y)}, 5, int(Tile::gas), cv::FILLED);
        next.move = {100, 0};
        committed.observe(obstructed, obstructed.units[0], 1.56, next);
        committed.choose(obstructed, obstructed.units[0], obstructed.units[1], 546, 1.56, next);
        check(!obstructed.blocked(me, me + next.move), "drop a committed dodge when gas closes the lane");
        scene.units[2].reloading = true;
        scene.units[2].refillAt = 3.;
        d = {};
        d.move = {100, 0};
        model.choose(scene, scene.units[0], scene.units[1], 546, 1.4, d);
        check(d.predictedAttackers == 1 && d.move.x == 100, "exclude reloading attacker");
    }
    {
        Brain brain;
        auto scene = duel(280);
        scene.mode = "solo_showdown";
        Decision d;
        for (int i = 0; i < 3; ++i) {
            scene.playerHealth = .95 - .16 * i;
            scene.units[1].health = .9 - .22 * i;
            d = brain.decide(scene, 1. + i * .2, smart, "colt", catalog.at("colt"), cfg);
        }
        check(d.survivalSeconds > .7 && d.survivalSeconds < .9 && d.killSeconds > .55 && d.killSeconds < .8,
              "estimate survival and finish times from observed damage");
        scene.playerHealth = .89;
        scene.units[1].shielded = true;
        d = brain.decide(scene, 1.6, smart, "colt", catalog.at("colt"), cfg);
        check(d.survivalSeconds < 0 && d.killSeconds < 0, "healing and shielding invalidate estimates");
    }
    {
        cv::Mat image = cv::Mat::zeros(90, 160, CV_8UC3);
        RecentBattleFrame frame{image(cv::Rect(5, 5, 140, 80)), 1.};
        auto copy = frame.pixels.clone();
        check(frame.repeated(copy, 1.03) && !frame.repeated(copy, 1.1) && !frame.repeated(copy, .99),
              "duplicate frame time limit");
        copy.at<cv::Vec3b>(79, 139)[2] = 1;
        check(!frame.repeated(copy, 1.03), "a single changed pixel requires inference");
    }
    {
        const auto &colt = catalog.at("colt");
        auto scene = duel(310);
        Brain brain;
        scene.units[1].bubble = true;
        scene.super = true;
        const auto first = brain.decide(scene, 1., smart, "colt", colt, cfg);
        check(!scene.units[1].invulnerable && !has(first, "super"), "save super while checking protection");
        const auto wait = brain.decide(scene, 1.12, smart, "colt", colt, cfg);
        check(scene.units[1].invulnerable && wait.actions.empty() && len(wait.aim) == 0,
              "do not fire into spawn bubble");
        scene.units[1].bubble = false;
        const auto fire = brain.decide(scene, 1.31, smart, "colt", colt, cfg);
        check(!scene.units[1].invulnerable && has(fire, "attack"), "fire when immunity expires");
        scene.units[1].shielded = true;
        scene.units.push_back({"enemy", {960, 880}});
        const auto switchTarget = Brain{}.decide(scene, 2., smart, "colt", colt, cfg);
        check(switchTarget.aim.y > 80, "prefer equivalent unshielded target");
        auto respawn = scene;
        respawn.mode = "duo_showdown";
        respawn.units[1].p = me + V(100, 0);
        respawn.units[1].shielded = false;
        respawn.units[1].bubble = true;
        const auto exposed = Brain{}.decide(respawn, 2., smart, "colt", colt, cfg);
        check(has(exposed, "attack") && exposed.aim.y > 80,
              "Prefer an exposed shot over a point-blank spawn bubble on first sight");
        scene.units.pop_back();
        const auto shield = Brain{}.decide(scene, 2., smart, "colt", colt, cfg);
        check(has(shield, "attack") && !has(shield, "super"), "damage shield is not immunity");
    }
    {
        Brain brain;
        auto scene = duel(400);
        const auto &colt = catalog.at("colt");
        cv::rectangle(scene.terrain, {381, 140}, {391, 190}, int(Tile::wall), cv::FILLED);
        brain.decide(scene, 1., smart, "colt", colt, cfg);
        scene.units[1].p.y += 36;
        const auto watch = brain.decide(scene, 1.1, smart, "colt", colt, cfg);
        check(watch.reason == "watching predicted corner exit" && !has(watch, "attack"),
              "anticipate an exit without firing through a wall");
        scene.units.pop_back();
        const auto lost = brain.decide(scene, 1.13, smart, "colt", colt, cfg);
        check(lost.reason == "watching predicted corner exit" && lost.actions.empty(),
              "briefly track a hidden runner");
        const auto stale = brain.decide(scene, 1.55, smart, "colt", colt, cfg);
        check(stale.reason != "watching predicted corner exit", "expire the hidden target");
    }
    {
        auto decide = [&](Brain &brain, Scene &scene, double t, const string &name) {
            scene.mode = "solo_showdown";
            return brain.decide(scene, t, smart, name, catalog.at(name), cfg);
        };
        Brain brain;
        auto scene = duel(280);
        scene.units[1].health = .78;
        check(has(decide(brain, scene, 1., "colt"), "attack"), "start damage observation");
        scene.units[1].health = .50;
        check(decide(brain, scene, 1.23, "colt").estimatedAttacks == 0, "one drop is insufficient");
        scene.units[1].health = .22;
        scene.super = scene.hyper = scene.gadget = true;
        const auto finish = decide(brain, scene, 1.46, "colt");
        check(finish.estimatedAttacks == 1 && std::abs(finish.damageFraction - .28) < .001 &&
                  finish.actions == vector<string>{"attack"},
              "save abilities for an observed one-attack finish");
        scene.units[1].shielded = true;
        check(decide(brain, scene, 1.65, "colt").estimatedAttacks == 0, "shield invalidates damage estimate");
        Brain contested;
        scene = duel(280);
        scene.units[1].health = .8;
        decide(contested, scene, 1., "colt");
        scene.units[1].health = .5;
        decide(contested, scene, 1.23, "colt");
        scene.units.push_back({"teammate", {1120, 440}});
        scene.units[1].health = .2;
        check(!decide(contested, scene, 1.46, "colt").estimatedAttacks, "do not attribute ally damage");
        Brain shell;
        scene = duel(390);
        scene.super = scene.hyper = true;
        check(!has(decide(shell, scene, 1., "shelly"), "super"), "save shelly super at range");
        scene.units[1].p = {1150, 540};
        auto burst = decide(shell, scene, 1.2, "shelly");
        check(has(burst, "super") && has(burst, "hypercharge"), "close shelly burst");
        Brain sniper;
        scene = duel(390);
        check(decide(sniper, scene, 1., "piper").move.x < 0, "piper keeps distance");
        Brain support;
        scene = duel(410);
        scene.super = true;
        scene.mode = "duo_showdown";
        scene.units[1].kind = "teammate";
        scene.units[1].health = .30;
        const auto heal = support.decide(scene, 1., smart, "poco", catalog.at("poco"), cfg);
        check(has(heal, "super") && heal.superAim.x > 90, "aim poco healing at wounded teammate");
        Brain critical;
        scene.playerHealth = .24;
        auto rescue = critical.decide(scene, 1., smart, "poco", catalog.at("poco"), cfg);
        Controls controls{full.at("buttons")};
        controls.apply(rescue, 1.);
        check(rescue.healing &&
                  std::ranges::any_of(controls.pending,
                                      [](const Event &e) { return e.pointer == 3 && e.action == 0; }),
              "healing retreat allows poco support input");
        Brain leap;
        scene = duel(385);
        scene.super = scene.ammoEmpty = true;
        check(!has(decide(leap, scene, 1., "edgar"), "super"), "do not jump with empty ammo");
    }
}

static void abilityContracts(const J &cfg, const J &catalog) {
    {
        const auto play = [&](const string &name, Scene s) {
            s.mode = "duo_showdown";
            s.super = true;
            return Brain{}.decide(s, 1., smart, name, catalog.at(name), cfg);
        };
        auto threat = duel(160);
        threat.ammoEmpty = true;
        const auto evade = play("piper", threat);
        check(has(evade, "super") && evade.superAim.x < -80 && !has(evade, "attack"),
              "jump away on empty ammo");
        threat.terrain.col(290).setTo(int(Tile::wall));
        check(!has(play("piper", threat), "super"), "reject blocked escape");
        check(!has(play("gale", duel(470)), "super") && has(play("gale", duel(170)), "super"),
              "reserve knockback for close threats");
        check(!has(play("jessie", duel(100)), "super") && has(play("jessie", duel(410)), "super"),
              "deploy turret within firing band");
        check(!has(play("gene", duel(390)), "super"), "avoid pulling a healthy enemy alone");
        auto pull = duel(390);
        pull.units.push_back({"teammate", {900, 620}});
        check(has(play("gene", pull), "super"), "pull toward nearby support");
        auto isolated = duel(330);
        isolated.units.back().health = .24;
        check(!has(play("belle", isolated), "super"), "avoid spending mark on nearly defeated target");
        isolated.units.back().health = .82;
        check(has(play("belle", isolated), "super"), "mark healthy target");
        const auto distantTarget = duel(410);
        check(!has(play("tara", distantTarget), "super"), "save distant area super");
        auto pair = distantTarget;
        pair.units.push_back({"teammate", {900, 620}});
        pair.units.push_back({"enemy", {1370, 610}});
        check(has(play("tara", pair), "super"), "catch grouped targets");
        pair.units.back().bubble = true;
        check(!has(play("tara", pair), "super"), "A spawning opponent is not a second damage target");
        pair.units.back().bubble = false;
        pair.units.back().shielded = true;
        check(!has(play("tara", pair), "super"), "Do not spend an area super for a shielded second target");
        auto zone = duel(350);
        check(!has(play("lou", zone), "super"), "save zone control in open space");
        zone.terrain(180, 450) = int(Tile::bush);
        check(has(play("lou", zone), "super"), "control an enemy bush");
        auto weak = duel(610);
        weak.units.back().health = .28;
        check(has(play("bull", weak), "super"), "charge isolated vulnerable target");
        weak.units.push_back({"enemy", {1630, 670}});
        check(!has(play("bull", weak), "super"), "avoid unsafe landing");
    }
    {
        Brain brain;
        auto scene = duel(395);
        scene.mode = "solo_showdown";
        Decision d;
        for (int i = 0; i < 11; ++i) {
            scene.units[1].p.y = 540 + 30 * ((i + 1) / 2);
            d = brain.decide(scene, 1. + i * .16, smart, "colt", catalog.at("colt"), cfg);
        }
        check(d.aimCorrection > 10 && has(d, "attack"),
              "apply learned dodge correction during stationary gaps");
        scene.cameraReliable = false;
        d = brain.decide(scene, 2.8, smart, "colt", catalog.at("colt"), cfg);
        check(d.aimCorrection == 0 && brain.forecast.opponents.empty(), "discard unreliable camera history");
    }
    {
        auto scene = duel(390);
        scene.mode = "duo_showdown";
        scene.units.push_back({"teammate", {1100, 540}});
        auto &player = scene.units[0];
        auto &enemy = scene.units[1];
        auto &mate = scene.units[2];
        enemy.id = 2;
        enemy.identity = "colt";
        enemy.reach = 546;
        enemy.velocity = {-150, 0};
        mate.health = .28;
        scene.projectiles.push_back({{1170, 540}, {1, 0}, ProjectileSide::ally});
        BattleStrategy model;
        Decision d;
        model.observe(scene, player, {}, 1., 546, d);
        check(model.focusedAllyTarget == 2 && d.role == "frontline",
              "recognize teammate fire and cover role");
        check(model.risk(enemy.p) > .8 && model.risk({100, 100}) < .1, "localized threat field");
        model.evaluate(scene, player, enemy, 546, 1., false, CombatForecast{}, d);
        check(d.strategy == "focus" && d.matchup == "colt" && d.escapeRoutes == 4,
              "focus a confirmed target");
        check(model.rescue(scene, player, mate, enemy, 546, d) && d.strategy == "screen" && d.move.x > 0,
              "screen an ally against direct fire");
        mate.health = .55;
        mate.velocity = {-140, 0};
        check(model.rescue(scene, player, mate, enemy, 546, d),
              "cover a retreating ally before critical health");
        mate.health = .28;
        scene.playerHealth = .38;
        check(!model.rescue(scene, player, mate, enemy, 546, d), "do not screen on critical health");
        scene.units[1].confidence = .3;
        model.observe(scene, player, {-90, 0}, 1.2, 546, d);
        check(model.contacts.at(2).position.x == 1260, "camera compensated memory");
        for (int i = 1; i <= 21; ++i)
            model.observe(scene, player, {}, 1.2 + i * .2, 546, d);
        check(model.contacts.empty() && model.risk({1260, 540}) == 0, "expire hidden enemies");
    }
    {
        auto scene = duel(480);
        scene.mode = "solo_showdown";
        auto &enemy = scene.units[1];
        enemy.id = 2;
        enemy.reach = 620;
        enemy.identity = "belle";
        BattleStrategy model;
        Decision d;
        model.observe(scene, scene.units[0], {}, 1., 400, d);
        scene.terrain.col(295).setTo(int(Tile::wall));
        scene.terrain.row(155).setTo(int(Tile::wall));
        scene.terrain.row(205).setTo(int(Tile::wall));
        model.evaluate(scene, scene.units[0], enemy, 400, 1., false, CombatForecast{}, d);
        check(d.escapeRoutes == 1 && d.strategy == "retreat", "avoid committing from a dead end");
        scene.terrain.setTo(0);
        enemy.p = {1390, 540};
        d.reason = "target in range";
        d.enemyStyle = "aggressive";
        model.observe(scene, scene.units[0], {}, 1.3, 546, d);
        model.evaluate(scene, scene.units[0], enemy, 546, 1.3, false, CombatForecast{}, d);
        model.move(scene, scene.units[0], &enemy, nullptr, 546, 1.3, d);
        check(d.strategy == "lure" && d.move.x < 0, "feign retreat against pursuit");
        enemy.lastVolley = 1.45;
        model.observe(scene, scene.units[0], {}, 1.46, 546, d);
        d.reason = "target in range";
        model.move(scene, scene.units[0], &enemy, nullptr, 546, 1.46, d);
        check(d.strategy == "counter" && d.move.x > 0, "counter after volley");
        scene.terrain(180, 320) = int(Tile::bush);
        Object cube{"power_cube", {1300, 540}};
        d.reason = "no visible target";
        model.move(scene, scene.units[0], nullptr, &cube, 546, 1.6, d);
        check(d.strategy == "ambush" && len(d.move) == 0, "hide by cube on a recently occupied route");
    }
    {
        auto arena = duel(360);
        arena.mode = "solo_showdown";
        arena.units[1].id = 2;
        arena.units[1].health = .9;
        arena.units[1].velocity = {0, 170};
        Decision attempt;
        attempt.actions = {"attack"};
        attempt.target = 2;
        attempt.flight = .3;
        attempt.aim = {95, 0};
        MatchReview review;
        J history = J::array();
        review.observe(arena, 0, history, "colt");
        Brain::ProjectileTrack track;
        track.observations = 3;
        track.fromAlly = true;
        track.sample.side = ProjectileSide::ally;
        track.velocity = {1280, 0};
        track.sample.point = me + V(200, 0);
        const std::array tracks{track};
        for (int i = 1; i <= 4; ++i) {
            arena.units[1].p = me + V(360, 0);
            review.measure(arena, attempt, i, {}, {});
            arena.units[1].p.y += 34;
            review.measure(arena, {}, i + .2, {}, tracks);
            arena.units[1].p.y += 43;
            review.measure(arena, {}, i + .45, {}, {});
        }
        check(review.shortLeads == 4 && review.misses == 4 && review.speeds.size() == 4, "lead error and speed");
        review.measure(arena, attempt, 5, {}, {});
        arena.units[1].health = .65;
        review.measure(arena, {}, 5.3, {}, {});
        check(review.hits == 1 && review.farthestHit > 350, "isolated damage after projectile arrival");
        review.measure(arena, attempt, 6, {}, {});
        arena.units[1].shielded = true;
        arena.units[1].health = .45;
        review.measure(arena, {}, 6.3, {}, {});
        check(review.hits == 1 && review.misses == 4, "discard shield ambiguity");
        arena.units[1].health.reset();
        arena.units[1].shielded = false;
        review.measure(arena, attempt, 6.4, {}, {});
        review.measure(arena, {}, 6.6, {}, tracks);
        review.measure(arena, {}, 6.7, {}, tracks);
        check(review.speeds.size() == 5 && review.hits == 1 && review.misses == 4,
              "measure one trajectory without inventing health evidence");
        arena.units.push_back({"teammate", me + V(48, 0)});
        review.measure(arena, attempt, 6.75, {}, {});
        review.measure(arena, {}, 6.95, {}, tracks);
        check(review.speeds.size() == 5, "a teammate on the firing line invalidates the sample");
        J entry = {{"brawler", "colt"}, {"result", "defeat"}};
        review.record(entry, 7.);
        history.push_back(entry);
        MatchReview learned;
        learned.observe(arena, 8, history, "colt");
        learned.apply(arena);
        check(arena.measuredSpeed == 1280 && arena.aimScale > 1 && arena.aimScale <= 1.12, "bounded aim");
        arena.mode = "trio_showdown";
        learned.observe(arena, 9, history, "colt");
        learned.apply(arena);
        check(arena.measuredSpeed == 0 && arena.aimScale == 1, "do not leak calibration between modes");
    }
    {
        auto scene = duel(375);
        scene.mode = "solo_showdown";
        scene.units[1].id = 2;
        scene.units[1].health = .9;
        Decision d;
        d.target = 2;
        d.strategy = "attack";
        d.matchup = "colt";
        d.move = {100, 0};
        MatchReview review;
        J history = J::array();
        review.observe(scene, 1., history, "shelly");
        review.assess(scene, d, 1.);
        scene.units[1].health = .65;
        review.assess(scene, d, 2.);
        scene.playerHealth = .6;
        d.move = {-100, 0};
        review.assess(scene, d, 3.);
        scene.playerHealth = .43;
        review.assess(scene, d, 4.);
        J entry = {{"brawler", "shelly"}, {"result", "defeat"}};
        review.record(entry, 4.2);
        check(entry["review"]["decisions"]["colt/attack"] == 0 &&
                  entry["review"]["decisions"]["colt/retreat"] == -1,
              "match review records both outcomes");
        history.push_back(entry);
        MatchReview next;
        next.observe(scene, 5., history, "shelly");
        check(next.bias.at("colt/retreat") == -1, "apply matchup-specific history");
        MatchReview other;
        other.observe(scene, 5., history, "piper");
        check(other.bias.empty(), "do not transfer outcome to another fighter");
    }
    {
        auto scene = duel(430);
        scene.mode = "solo_showdown";
        auto &foe = scene.units[1];
        foe.id = 2;
        foe.reach = 640;
        BattleStrategy model;
        Decision d;
        d.reason = "target in range";
        d.move = {0, 100};
        model.observe(scene, scene.units[0], {}, 1., 546, d);
        model.evaluate(scene, scene.units[0], foe, 546, 1., false, CombatForecast{}, d);
        model.move(scene, scene.units[0], &foe, nullptr, 546, 1., d);
        check(d.strategy == "strafe" && std::abs(d.move.y) > 80, "vary lateral movement against a sniper");
        scene.planBias["unknown/strafe"] = -2;
        d.strategy = "hold";
        d.reason = "target in range";
        model.move(scene, scene.units[0], &foe, nullptr, 546, 1., d);
        check(d.strategy != "strafe", "avoid repeating a losing maneuver");
        cv::rectangle(scene.terrain, {389, 162}, {396, 198}, int(Tile::wall), cv::FILLED);
        model.plan = "flank";
        model.plannedMove = {0, 90};
        d.reason = "blocked firing line";
        model.observe(scene, scene.units[0], {}, 1.3, 546, d);
        auto committed = model;
        auto steady = d;
        committed.move(scene, scene.units[0], &foe, nullptr, 546, 1.3, steady, {0, 1});
        check(steady.move.y > 0 && steady.reason == "flanking from cover",
              "do not reverse an ongoing flank for a new feint");
        model.move(scene, scene.units[0], &foe, nullptr, 546, 1.3, d);
        check(d.strategy == "switch" && d.move.y < 0, "show opposite flank first");
        d.reason = "blocked firing line";
        model.observe(scene, scene.units[0], {}, 1.55, 546, d);
        model.move(scene, scene.units[0], &foe, nullptr, 546, 1.55, d);
        check(d.move.y > 0 && d.reason == "switching flanks", "reverse feint behind cover");
    }
    {
        auto scene = duel(320);
        scene.mode = "trio_showdown";
        scene.units.push_back({"teammate", {960, 690}});
        scene.units[1].id = 2;
        BattleStrategy model;
        Decision d;
        d.reason = "target in range";
        model.observe(scene, scene.units.front(), {}, 1., 450, d);
        model.evaluate(scene, scene.units.front(), scene.units[1], 450, 1., false, CombatForecast{}, d);
        model.move(scene, scene.units.front(), &scene.units[1], nullptr, 450, 1., d);
        check(d.role == "flank" && d.move.y < 0 && d.strategy == "flank",
              "open a distinct allied firing angle");
        d.reason = "target in range";
        d.move = {0, 100};
        model.move(scene, scene.units.front(), &scene.units[1], nullptr, 450, 1., d, {0, 1});
        check(d.reason != "opening a second firing angle" && d.move.y > 0,
              "do not reverse an ongoing dodge to split firing angles");
    }
}

static void catalogContracts(const J &cfg, const J &catalog, const J &full) {
    auto turn = replay("tests/replays/turn_and_shield.json", full);
    auto &aims = turn["frames"];
    check(vec(aims[2]["aim"]).y > 30 && std::abs(vec(aims[3]["aim"]).y) < 1 && vec(aims[4]["aim"]).y < -20 &&
              std::abs(vec(aims[7]["aim"]).y - vec(aims[8]["aim"]).y) < 1,
          "do not lead a newly reversed, missing or camera-shifted target in the old direction");
    check(aims[9]["target"] == aims[9]["perception"]["units"][2]["track"],
          "direct shots cannot pass through an enemy spawnable");
    auto volley = replay("tests/replays/ready_loop.json", full);
    std::map<string, int> used;
    for (auto &frame : volley["frames"])
        for (auto &action : frame["actions"])
            ++used[action.get<string>()];
    check(used["gadget"] == 1 && used["hypercharge"] == 1 && used["super"] == 1 && used["attack"] == 6,
          "ability readiness flicker should not consume every input");
    auto ammo = replay("tests/replays/ammo.json", full);
    const auto &events = ammo["frames"];
    check(events[1]["actions"] == J::array({"attack"}) && events[2]["reload_limited"] == true &&
              events[2]["actions"].empty() && events[3]["actions"] == J::array({"attack"}) &&
              events[4]["waited_for_ammo"] == true && events[4]["actions"] == J::array({"gadget"}) &&
              events[5]["actions"] == J::array({"super", "attack"}) &&
              events[6]["actions"] == J::array({"attack"}) && events[7]["actions"] == J::array({"gadget"}),
          "uncertain ammo, confirmed reload, ability category and healing");
    auto custom = duel(180);
    custom.gadget = custom.hyper = custom.super = true;
    custom.gadgetType = "defense";
    const Script commands{
        "commands.pyla", {}, {"movement = (72, 0)", "use_gadget()", "use_hypercharge()", "attack()"}};
    const auto command = Brain{}.decide(custom, 1, commands, "colt", catalog.at("colt"), cfg);
    check(command.actions == vector<string>{"gadget", "hypercharge", "attack"} && command.move == V(72, 0),
          "preserve explicit commands");
    Tracker crossing;
    auto pairScene = duel(300);
    int movingDown = 0;
    for (int i = 0; i < 4; i++) {
        pairScene.units = {
            {"player", me}, {"enemy", {1260., 480. + 40 * i}}, {"enemy", {1260., 600. - 40 * i}}};
        if (i % 2)
            std::swap(pairScene.units[1], pairScene.units[2]);
        crossing.update(pairScene, 1 + i * .1, true, {});
        int id = pairScene.units[1 + i % 2].id;
        if (!i)
            movingDown = id;
        check(movingDown == id, "crossing targets exchanged tracks");
    }
    auto threat = duel(300);
    threat.units.push_back({"enemy", me + V(0, 320)});
    Brain defender;
    auto original = defender.decide(threat, 1, smart, "colt", catalog.at("colt"), cfg);
    threat.units.push_back({"teammate", me + V(15, 270)});
    threat.units.back().health = .2;
    auto nowUrgent = defender.decide(threat, 1.15, smart, "colt", catalog.at("colt"), cfg);
    check(original.target != nowUrgent.target && nowUrgent.aim.y > 85,
          "switch a locked target to protect a nearby wounded ally");
    auto blocked = duel(300);
    blocked.terrain.col(365).setTo(int(Tile::wall));
    check(!has(Brain{}.decide(blocked, 1, smart, "colt", catalog.at("colt"), cfg), "attack") &&
              has(Brain{}.decide(blocked, 1, smart, "barley", catalog.at("barley"), cfg), "attack"),
          "respect the catalog when a wall blocks direct fire");
    std::cout << "Combat: reversal, drop, summon, ally priority, ammo and ability limits OK\n";
    check(showdown::profiles.size() == catalog.size(), "tactics must cover the entire catalog");
    int mobile = 0, unsafe = 0, close = 0, ranged = 0, throws = 0, leftCover = 0, charged = 0, badStarts = 0;
    for (auto &[name, info] : catalog.items()) {
        const double range = info.at("attack_range"), safe = info.at("safe_range");
        const bool lob = info.at("ignore_walls_for_attacks");
        const bool melee = range <= 256 && safe == 0;
        const auto step = [&](Scene &s, const Script &style = smart) {
            return Brain{}.decide(s, 1, style, name, info, cfg);
        };
        check(showdown::profiles.contains(name), "missing tactics for " + name);
        const auto &profile = showdown::profiles.at(name);
        check(profile.innerPercent >= 0 && profile.innerPercent < profile.outerPercent &&
                  profile.outerPercent <= 100 && profile.gadgetPercent > 0 && profile.gadgetPercent <= 100,
              "invalid tactical distances for " + name);
        for (const string mode : {"solo_showdown", "duo_showdown", "trio_showdown"}) {
            auto mid = duel(range * (profile.innerPercent + profile.outerPercent) * .005);
            mid.mode = mode;
            auto strafe = step(mid);
            check(std::abs(strafe.move.y) > 80, "stay in firing band " + name + " " + mode);
            auto beyond = duel(range * (profile.outerPercent + 4) * .01);
            beyond.mode = mode;
            check(step(beyond).move.x > 80, "close to preferred distance " + name + " " + mode);
            if (profile.innerPercent > 0) {
                auto nearEnemy = duel(range * (profile.innerPercent - 4) * .01);
                nearEnemy.mode = mode;
                check(step(nearEnemy).move.x < -80,
                      "back off inside preferred distance " + name + " " + mode);
            }
            auto protectedEnemy = duel(.60 * range);
            protectedEnemy.mode = mode;
            protectedEnemy.units[1].bubble = true;
            protectedEnemy.super = protectedEnemy.hyper = protectedEnemy.gadget = true;
            auto holdFire = step(protectedEnemy);
            check(!has(holdFire, "super") && !has(holdFire, "hypercharge") && !has(holdFire, "gadget"),
                  "protected opponent " + name + " " + mode);
        }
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
    for (const string name : {"tick", "willow"}) {
        auto close = duel(120);
        auto distant = duel(460);
        const auto first = Brain{}.decide(close, 1., smart, name, catalog.at(name), cfg);
        const auto second = Brain{}.decide(distant, 1., smart, name, catalog.at(name), cfg);
        check(has(first, "attack") && first.groundTargeted && std::abs(first.aim.x - 69) < 2 &&
                  has(second, "attack") && second.groundTargeted && std::abs(second.aim.x - 175) < 2,
              "Scale the throw to the measured near and far landing points for " + name);
        Controls controls;
        controls.buttons = full.at("buttons");
        const auto send = [](const Event &) {};
        controls.apply(second, 1.);
        controls.flush(1.06, send);
        check(controls.active.at(2) == vec(controls.buttons.at("attack")) + second.aim,
              "Keep the landing point held while the reticle settles");
        controls.flush(1.14, send);
        check(!controls.active.contains(2), "Release the throw before the next attack");
    }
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

void combatContracts() {
    const auto full = settings("cfg");
    const auto &cfg = full.at("native");
    const auto catalog = load("cfg/brawlers_info.json");
    targetingContracts(cfg, catalog, full);
    abilityContracts(cfg, catalog);
    catalogContracts(cfg, catalog, full);
}
