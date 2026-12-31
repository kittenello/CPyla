import argparse
import json
from collections import Counter
from pathlib import Path
from statistics import median


def summarize(root):
    groups = {}
    for file in sorted(root.glob("*/review.json")):
        capture = json.loads(file.read_text(encoding="utf-8"))
        match = capture["match"]
        if match.get("result") == "interrupted":
            continue
        review = match.get("review", {})
        mode = review.get("mode", "")
        if not mode.endswith("showdown"):
            continue
        key = (match["brawler"], mode, review.get("map", ""))
        groups.setdefault(key, []).append(match)
    summary = {}
    for key, games in groups.items():
        cutoff = 4 if key[1] == "solo_showdown" else 2
        ranks = [game["place"] for game in games if game.get("place", 0) > 0]
        reviews = [g["review"] for g in games]
        aims = [r["aim"] for r in reviews if "aim" in r]
        speeds = [a["speed_px_s"] for a in aims if a.get("speed_px_s")]
        summary["/".join(key)] = {
            "matches": len(games),
            "ranked": len(ranks),
            "unranked": len(games) - len(ranks),
            "median_rank": median(ranks) if ranks else None,
            "top_fraction_of_ranked": sum(p <= cutoff for p in ranks) / len(ranks) if ranks else None,
            "median_seconds": round(median(g["duration_s"] for g in games), 2),
            "last_team_visible": sum(r.get("last_team_visible") is True for r in reviews),
            "end_risks": dict(Counter(
                r.get("end_risk", "unknown") for r in reviews if not r.get("last_team_visible")
            )),
            "stuck_events": sum(r.get("escapes", 0) for r in reviews),
            "observed_hits": sum(a.get("hits", 0) for a in aims),
            "estimated_misses": sum(a.get("misses", 0) for a in aims),
            "median_speed_px_s": median(speeds) if speeds else None,
            "farthest_hit_px": max((a.get("farthest_hit_px", 0) for a in aims), default=0) or None,
        }
    return summary


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("groups", nargs="+", type=Path)
    args = parser.parse_args()
    print(json.dumps({str(root): summarize(root) for root in args.groups}, indent=2, ensure_ascii=False))
