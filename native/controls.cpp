#include "core.hpp"

void Controls::cancelAttack(double t, bool immediate) {
    if (!immediate && attack == Attack::cancelling)
        return;
    std::erase_if(pending, [](const Event &e) { return e.pointer == 2; });
    chargeDeadline = -1;
    attack = Attack::none;
    if (!active.contains(2))
        return;
    const V origin = vec(buttons.at("attack"));
    if (len(active.at(2) - origin) > 0)
        pending.push_back({2, 2, origin, t, {}});
    pending.push_back({2, 1, origin, t + (immediate ? 0 : .025), {}});
    attack = Attack::cancelling;
}

void Controls::guard(const Decision &d, double t) {
    if (len(d.move) <= 1)
        std::erase_if(pending, [](const Event &e) { return e.pointer == 1; });
    else
        for (auto &e : pending)
            if (e.pointer == 1 && e.action == 2) {
                const V next = vec(buttons.at("movement_joystick")) + norm(d.move);
                e.point = {std::clamp(next.x, 0., 1919.), std::clamp(next.y, 0., 1079.)};
            }
    const auto has = [&](const string &action) {
        return std::ranges::find(d.actions, action) != d.actions.end();
    };
    if (d.cancelKick) {
        if (attack == Attack::kick || d.protectAttack)
            cancelAttack(t, false);
    } else if (has("kick_ball") && d.aim.y <= -20 && attack != Attack::kick) {
        std::erase_if(pending, [](const Event &e) { return e.pointer == 2; });
        chargeDeadline = -1;
    } else if (attack != Attack::kick &&
               (d.protectAttack || has("kick_ball") || has("cancel_attack") || d.healing)) {
        cancelAttack(t, false);
    }
}

void Controls::apply(const Decision &d, double t) {
    guard(d, t);
    const bool reserved = d.protectAttack || d.healing || attack == Attack::kick ||
                          std::ranges::any_of(d.actions, [](const string &a) {
                              return a == "kick_ball" || a == "cancel_attack";
                          });
    auto add = [&](int id, int a, V p, double due) {
        if (a == 2)
            std::erase_if(pending, [&](auto &e) { return e.pointer == id && e.action == 2; });
        pending.push_back({id, a, p, due, {}});
    };
    auto busy = [&](int id) {
        return active.contains(id) || std::ranges::any_of(pending, [=](auto &e) { return e.pointer == id; });
    };
    const auto dragPoint = [](V p) { return V(std::clamp(p.x, 0., 1919.), std::clamp(p.y, 0., 1079.)); };
    if (len(d.move) > 1) {
        V origin = vec(buttons.at("movement_joystick"));
        const auto point = dragPoint(origin + norm(d.move));
        const bool starting = std::ranges::any_of(
            pending, [](const Event &e) { return e.pointer == 1 && (e.action == 0 || e.action == 2); });
        if (d.regrabMovement && active.contains(1) && !starting) {
            add(1, 1, active.at(1), t);
            add(1, 0, origin, t + .017);
            add(1, 2, point, t + .029);
        } else if (!starting) {
            if (!busy(1))
                add(1, 0, origin, t);
            const auto last = active.find(1);
            if (last == active.end() || len(last->second - point) >= 2)
                add(1, 2, point, t);
        }
    } else {
        if (active.contains(1))
            add(1, 1, active[1], t);
    }
    if (d.menuTap && !busy(6)) {
        add(6, 0, *d.menuTap, t);
        add(6, 1, *d.menuTap, t + .028);
    }
    for (auto a : d.actions) {
        if (a == "open_daily_gift") {
            if (!busy(6)) {
                const V start(1172, 594), finish(644, 594);
                add(6, 0, start, t);
                for (int i = 1; i <= 8; ++i)
                    pending.push_back({6, 2, start + (finish - start) * (i / 8.), t + i * .016, {}});
                add(6, 1, finish, t + .14);
            }
            continue;
        }
        if (a.starts_with("text:")) {
            pending.push_back({0, 0, {}, t, a.substr(5)});
            pending.push_back({0, 0, {}, t, {}, 66});
            pending.push_back({0, 1, {}, t, {}, 66});
            continue;
        }
        if (a == "cancel_attack" || (reserved && (a == "attack" || a == "down" || a == "up" || a == "super")))
            continue;
        if (a == "heal_super") {
            if (!d.healing || attack == Attack::kick)
                continue;
            a = "super";
        }
        if (a == "kick_ball") {
            if (d.cancelKick || d.aim.y > -20 || attack == Attack::kick)
                continue;
            const V origin = vec(buttons.at("attack"));
            const V aim = dragPoint(origin + d.aim);
            if (aim.y - origin.y > -20) {
                cancelAttack(t, false);
                continue;
            }
            attack = Attack::kick;
            if (!active.contains(2))
                add(2, 0, origin, t);
            add(2, 2, aim, t);
            add(2, 1, aim, t + .065);
            pending.back().kick = true;
            pending.back().clearance = d.reason == "clearing the ball away from goal";
            continue;
        }
        if (a == "up") {
            if (active.contains(2) && attack == Attack::charging) {
                attack = Attack::shot;
                chargeDeadline = -1;
                if (len(d.aim) > 0) {
                    const V aim = dragPoint(vec(buttons.at("attack")) + d.aim);
                    add(2, 2, aim, t);
                    add(2, 1, aim, t + .009);
                } else
                    add(2, 1, active[2], t);
            }
            continue;
        }
        bool hold = a == "down";
        if (hold)
            a = "attack";
        int id = a == "attack" ? 2 : a == "super" ? 3 : a == "gadget" ? 4 : a == "hypercharge" ? 5 : 6;
        if (busy(id))
            continue;
        V p = vec(buttons.at(a));
        if (id == 2) {
            attack = hold ? Attack::charging : Attack::shot;
            chargeDeadline = hold ? t + (d.chargeLimit > 0 ? d.chargeLimit : .5) : -1;
        }
        add(id, 0, p, t);
        const V aim = a == "attack" ? d.aim : a == "super" ? d.superAim : V{};
        if (len(aim) > 0) {
            p = dragPoint(p + aim);
            add(id, 2, p, t + .009);
        }
        if (!hold) {
            add(id, 1, p, t + (id == 2 && d.groundTargeted ? .125 : .028));
            pending.back().bushShot = id == 2 && d.bushShot;
        }
    }
}
void Controls::release(double t, bool keepMovement) {
    pending.clear();
    cancelAttack(t, true);
    for (auto &[id, p] : active)
        if (id != 2 && (!keepMovement || id != 1 || len(p - vec(buttons.at("movement_joystick"))) < 2))
            pending.push_back({id, 1, p, t, {}});
}
void Controls::flush(double t, const std::function<void(const Event &)> &send) {
    if (chargeDeadline >= 0 && t >= chargeDeadline)
        cancelAttack(t, true);
    if (pending.empty())
        return;
    std::stable_sort(pending.begin(), pending.end(), [](auto &a, auto &b) { return a.due < b.due; });
    while (!pending.empty() && pending.front().due <= t) {
        auto e = pending.front();
        send(e);
        pending.erase(pending.begin());
        if (!e.text.empty() || e.keycode)
            continue;
        if (e.action == 1) {
            active.erase(e.pointer);
            if (e.pointer == 2) {
                attack = Attack::none;
                chargeDeadline = -1;
            }
        } else
            active[e.pointer] = e.point;
    }
}

int inputAgeLimitMs(const J &options, const J &providers) {
    const bool cpu =
        std::ranges::any_of(providers, [](const auto &model) { return model.at("provider") == "cpu"; });
    const auto age = options.value("max_age_ms", 180);
    return cpu && age == 180 ? options.value("cpu_max_age_ms", 320) : age;
}

InputTimeline::InputTimeline(const J &buttons, double age, uint64_t initial)
    : controls{buttons}, maxAge(age), generation(initial) {
    check(std::isfinite(age) && age > 0 && age <= .5, "invalid input age budget");
}

void InputTimeline::clear(double t, const EventSink &send) {
    if (chargeSource >= 0)
        interruptedCharge = chargeSource;
    chargeSource = -1;
    controls.release(t);
    controls.flush(t, send);
    deadline = lastMove = -1;
    cadence = 0;
}

double InputTimeline::nextWake() const {
    double due = controls.active.empty() ? INFINITY : deadline;
    if (controls.chargeDeadline >= 0)
        due = std::min(due, controls.chargeDeadline);
    for (const auto &event : controls.pending)
        due = std::min(due, event.due);
    return due;
}

void InputTimeline::tick(double t, uint64_t current, const EventSink &send) {
    if (generation != current) {
        clear(t, send);
        generation = current;
    } else if (t >= deadline && (!controls.active.empty() || !controls.pending.empty())) {
        timeouts += controls.active.contains(1) ||
                    std::ranges::any_of(controls.pending, [](const Event &e) { return e.pointer == 1; });
        clear(t, send);
    } else {
        controls.flush(t, send);
        if (chargeSource >= 0 && controls.attack != Controls::Attack::charging) {
            interruptedCharge = chargeSource;
            chargeSource = -1;
        }
    }
}

bool InputTimeline::submit(const Decision &d, double received, uint64_t source, double t, uint64_t current,
                           const EventSink &send) {
    if (source == current && d.input == InputIntent::release) {
        clear(t, send);
        generation = current;
        return false;
    }
    const double age = t - received;
    const bool startCharge = std::ranges::find(d.actions, "down") != d.actions.end();
    if (source != current || !std::isfinite(age) || age < 0 || age > maxAge + 1e-9 ||
        d.input == InputIntent::discard) {
        tick(t, current, send);
        if (source == current && startCharge && std::isfinite(received) && age >= 0)
            interruptedCharge = received;
        ++rejected;
        return false;
    }
    if (d.input == InputIntent::bridge) {
        if (current == generation && t < deadline)
            controls.release(t, true);
        tick(t, current, send);
        return false;
    }
    if (current == generation && t < deadline)
        controls.guard(d, t);
    tick(t, current, send);
    const bool moving = len(d.move) > 1;
    if (moving) {
        if (lastMove >= 0) {
            double sample = std::clamp(t - lastMove, 0., .25);
            cadence = std::max(sample, cadence * .8);
        }
        lastMove = t;
    } else {
        lastMove = -1;
        cadence = 0;
    }
    // A late sample cannot extend the lease. Only a new accepted command can do so.
    const double hold = std::clamp(std::max({1.25 * maxAge, 2 * age, 1.4 * cadence + .02}), .145, .285);
    controls.apply(d, t);
    const bool charging = controls.attack == Controls::Attack::charging;
    const bool swiping = std::ranges::any_of(controls.pending, [](const Event &e) {
        return e.pointer == 6 && e.action == 2;
    });
    deadline = std::max(received + maxAge, t + (swiping ? .16 : moving || charging ? hold : .035));
    if (startCharge) {
        if (charging)
            chargeSource = received;
        else
            interruptedCharge = received;
    }
    if (!charging)
        chargeSource = -1;
    bool issued = false;
    for (const auto &event : controls.pending) {
        if (event.kick)
            deadline = std::max(deadline, event.due + .01);
        issued |= event.due <= t;
    }
    controls.flush(t, send);
    return issued;
}
