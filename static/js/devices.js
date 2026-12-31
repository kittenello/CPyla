(() => {
    const byId = id => document.getElementById(id);
    const choice = byId("deviceChoice");
    const device = sessionStorage.getItem("cpyla.device") || "default";
    let known = [];
    const json = (method, body = {}) => ({method, headers: {"Content-Type":"application/json"}, body: JSON.stringify(body)});
    const error = e => showToast(e.message || String(e), "error");
    const show = async () => {
        const a = await fetchJSON("/api/instances");
        known = a.items;
        const r = known.find(s => s.device === device) || {};
        const providers = [...new Set(Object.values(r.models || {}).map(m => m.provider))].join(" + ");
        const parts = [r.state, r.brawler, r.match ? "Матч " + r.match : "", (r.strategy || "").replace(".pyla",""), providers, r.is_running && Number.isFinite(r.age_ms) ? Math.round(r.age_ms) + " мс" : "", r.last_error];
        byId("deviceState").textContent = parts.filter(Boolean).join(" · ") || "Ожидание";
        byId("deviceState").title = byId("deviceState").textContent;
    };
    const refresh = async () => {
        await show();
        const devices = await fetchJSON("/api/adb/devices");
        const online = devices.devices.map(x => x.serial);
        const ids = [...new Set(["default",device,...online,...known.map(x => x.device)])];
        choice.replaceChildren(...ids.map(id => new Option(id === "default" ? "Выбрать ADB" : id + (online.includes(id) ? "" : " · offline"), id)));
        choice.value = device;
    };
    choice.onchange = () => {sessionStorage.setItem("cpyla.device",choice.value);location.reload();};
    byId("refreshDevices").onclick = () => refresh().catch(error);
    byId("appExit").onclick = async () => {
        if (!confirm("Остановить все устройства, сохранить прогресс и закрыть CPyla? Закрытие одной вкладки оставит сессии активными.")) return;
        try {await fetchJSON("/api/exit",json("POST"));document.body.textContent = "CPyla завершает работу. Вкладку можно закрыть.";} catch(e){error(e);}
    };
    refresh().catch(error);
    setInterval(()=>{if(!document.hidden)show().catch(()=>{byId("deviceState").textContent="Ядро недоступно. Запустите CPyla.exe повторно.";});},1800);
})();
