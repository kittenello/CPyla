#include "core.hpp"

string Scene::terrainDigest() const {
    if (terrain.empty())
        return {};
    const auto mask = terrain.isContinuous() ? terrain : terrain.clone();
    return hash256(string(reinterpret_cast<const char *>(mask.data), mask.total()));
}

Tile Scene::tileAt(V p) const {
    if (terrain.empty() || p.x < 0 || p.y < 0 || p.x >= 1920 || p.y >= 1080)
        return Tile::unknown;
    return Tile(terrain(cvFloor(p.y * terrain.rows / 1080.), cvFloor(p.x * terrain.cols / 1920.)));
}

bool Scene::hazardous(V from, V to, double radius) const {
    const auto step = to - from;
    const auto length2 = step.dot(step);
    for (const auto &zone : activeHazards.empty() ? hazards : activeHazards) {
        if (zone.confidence < .7)
            continue;
        const auto delta = zone.point - from;
        const double ratio = length2 > 0 ? std::clamp(delta.dot(step) / length2, 0., 1.) : 0.;
        if (len(delta - step * ratio) <= zone.radius + radius)
            return true;
    }
    return false;
}

void LocalMap::update(Scene &s, V camera, double t) {
    if (!s.cameraReliable || seen < 0 || t <= seen || t - seen > .35 ||
        (!mapId.empty() && !s.mapId.empty() && s.mapId != mapId)) {
        previous.release();
        active.clear();
    }
    if (!s.mapId.empty())
        mapId = s.mapId;
    for (auto &zone : active)
        zone.point += camera;
    std::erase_if(active, [&](const Hazard &zone) {
        return t - zone.seen >= zone.lifetime - 1e-8 || zone.point.x < -zone.radius ||
               zone.point.x > 1920 + zone.radius || zone.point.y < -zone.radius ||
               zone.point.y > 1080 + zone.radius;
    });
    for (auto zone : s.hazards) {
        if (zone.confidence < .7)
            continue;
        zone.seen = t;
        const auto same = std::ranges::find_if(active, [&](const Hazard &prior) {
            return prior.kind == zone.kind && len(prior.point - zone.point) <= (zone.kind == "mine" ? 14 : 5) &&
                   std::abs(prior.radius - zone.radius) < 6;
        });
        if (same != active.end()) {
            if (same->seen < t || same->confidence < zone.confidence) {
                if (zone.kind == "mine" && t > same->seen && s.cameraReliable) {
                    zone.lifetime = std::max(zone.lifetime, 1.25);
                    zone.point = (zone.point + same->point) * .5;
                }
                *same = zone;
            }
        } else {
            if (active.size() == 64)
                active.erase(std::ranges::min_element(active, {}, &Hazard::seen));
            active.push_back(zone);
        }
    }
    s.activeHazards = active;
    s.rememberedTiles = 0;
    // Store only the raw preceding observation, never feed inferred tiles back into memory.
    cv::Mat1b raw = s.terrain;
    if (s.partialTerrain && !previous.empty() && previous.size() == raw.size()) {
        s.terrain = raw.clone();
        const int dx = cvRound(camera.x * raw.cols / 1920.), dy = cvRound(camera.y * raw.rows / 1080.);
        for (int y = std::max(0, dy); y < std::min(raw.rows, raw.rows + dy); ++y)
            for (int x = std::max(0, dx); x < std::min(raw.cols, raw.cols + dx); ++x) {
                if (raw(y, x) != int(Tile::unknown))
                    continue;
                auto tile = Tile(previous(y - dy, x - dx));
                if (tile == Tile::wall || tile == Tile::indestructibleWall || tile == Tile::ropeFence ||
                    tile == Tile::water || tile == Tile::bush) {
                    s.terrain(y, x) = int(tile);
                    ++s.rememberedTiles;
                }
            }
    }
    previous = raw;
    seen = t;
}

void associateGemMarkers(Scene &s, const vector<V> &markers) {
    for (auto point : markers) {
        Object *best = nullptr;
        double first = INFINITY, second = INFINITY;
        for (auto &u : s.units) {
            if ((u.kind != "player" && u.kind != "teammate" && u.kind != "enemy") || u.confidence < .65)
                continue;
            const auto delta = u.p - point;
            if (std::abs(delta.x) > 29 || delta.y < 105 || delta.y > 225)
                continue;
            const double cost = std::hypot(delta.x, .45 * (delta.y - 165));
            if (cost < first) {
                second = first;
                first = cost;
                best = &u;
            } else
                second = std::min(second, cost);
        }
        if (best && second - first >= 8)
            best->gemCarrier = true;
    }
}
