const assert = require("node:assert/strict");
const fs = require("node:fs");
const vm = require("node:vm");

const handlers = {};
const input = { value: "", closest: () => null, addEventListener(type, fn) { handlers[type] = fn; } };
const view = {};
const fields = { playerTagInput: input, playerTagForm: input, "view-queue": view };
const document = {
    addEventListener() {},
    getElementById: id => fields[id],
    querySelector: () => null,
    querySelectorAll: () => [],
};
const ctx = vm.createContext({ document, sessionStorage: { getItem: () => "default" } });
vm.runInContext(fs.readFileSync("static/js/app.js", "utf8"), ctx);
const state = vm.runInContext("state", ctx);
const profile = process.argv[2] ? JSON.parse(fs.readFileSync(process.argv[2], "utf8")) : {
    ok: true, player_tag: "#2PP", player_name: "Test", stats: {
        gene: { trophies: 35, win_streak: 3, power_level: 8 },
        colt: { trophies: 100, win_streak: 0, power_level: 11 },
        shelly: { trophies: 0, win_streak: 6, power_level: 2 },
    },
};
const calls = [];
state.bootstrap = {
    brawlers: [...Object.keys(profile.stats), "unknown"].map(name => ({ name })),
    settings: { general: { player_tag: "" } },
    queue: [], auth: { premium: false },
};
state.selectedBrawler = "gene";
ctx.bindBrawlerScrollbar = ctx.renderDashboard = ctx.renderQueueDock = ctx.showToast = () => {};
ctx.fetchJSON = async (path, options) => {
    calls.push(path);
    if (!options) {
        if (path !== "/api/player?tag=" + profile.player_tag.slice(1)) throw new Error("Missing");
        return profile;
    }
    assert.equal(options.method, "PUT");
    return { player_tag: JSON.parse(options.body).player_tag, items: [] };
};

async function test() {
    ctx.renderQueue();
    assert.match(view.innerHTML, /id="savePlayerTagBtn"/);
    input.value = profile.player_tag.slice(1).toLowerCase();
    handlers.input({ target: input });
    assert.equal(calls.length, 0);
    const save = () => handlers.submit({ preventDefault() {} });
    await save();
    assert.deepEqual(calls, ["/api/player?tag=" + profile.player_tag.slice(1), "/api/player"]);
    assert.equal(state.bootstrap.settings.general.player_tag, profile.player_tag);
    assert.ok(view.innerHTML.includes('id="queueTrophies" type="number" min="0" value="' + profile.stats.gene.trophies + '"'));
    assert.ok(view.innerHTML.includes('id="queueWinStreak" type="number" min="0" value="' + profile.stats.gene.win_streak + '"'));
    for (const key of ["trophies", "win_streak", "power_level"]) {
        for (const direction of ["asc", "desc"]) {
            state.brawlerSortDirection = direction;
            ctx.handleBrawlerSortChange({ target: { value: key } });
            const names = Array.from(ctx.renderBrawlerCards().matchAll(/data-brawler="([^"]+)"/g), m => m[1]);
            assert.equal(names.length, Object.keys(profile.stats).length);
            const values = names.map(name => profile.stats[name][key]);
            assert.deepEqual(values, [...values].sort((a, b) => direction === "asc" ? a - b : b - a));
        }
    }
    state.bootstrap.runtime = { last_score: { brawler: "gene", observed_at: Date.now() / 1000,
        trophies: 48, win_streak: 4 } };
    const updated = ctx.renderSelectedBrawlerEditor({ name: "gene" });
    assert.match(updated, /id="queueTrophies"[^>]*value="48"/);
    assert.match(updated, /id="queueWinStreak"[^>]*value="4"/);
    state.bootstrap.runtime.last_score.win_streak_below_two = true;
    assert.match(ctx.renderSelectedBrawlerEditor({ name: "gene" }), /placeholder="&lt;2"/);
    state.bootstrap.runtime.last_score.observed_at -= 60;
    assert.equal(ctx.getLiveBrawlerStats("gene").win_streak, profile.stats.gene.win_streak);
    input.value = "#2QQQQ";
    await save();
    assert.equal(state.bootstrap.settings.general.player_tag, profile.player_tag);
    assert.equal(state.playerInfo, profile);
    input.value = "#";
    await save();
    assert.equal(state.bootstrap.settings.general.player_tag, "");
    assert.equal(ctx.hasLivePlayerStats(), false);
    assert.equal(state.brawlerSort, "alphabetical");
    console.log("Player sync passed for", Object.keys(profile.stats).length, "brawlers");
}
test().catch(error => { console.error(error); process.exitCode = 1; });
