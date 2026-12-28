(() => {
    const byId = id => document.getElementById(id);
    const choice = byId("deviceChoice");
    const device = sessionStorage.getItem("cpyla.device") || "default";
    const dialog = document.createElement("dialog");
    dialog.id = "devicePanel";
    dialog.dataset.i18nSkip = "";
    document.body.append(dialog);
    let known = [], online = [], last = {};
    const json = (method, body = {}) => ({method, headers: {"Content-Type":"application/json"}, body: JSON.stringify(body)});
    const error = e => showToast(e.message || String(e), "error");
    const show = async () => {
        const a = await fetchJSON("/api/instances");
        known = a.items;
        const r = known.find(s => s.device === device) || {};
        last = r;
        if(byId("currentProfileName")) {
            byId("currentProfileName").textContent = device === "default" ? "Выберите эмулятор в верхнем меню ADB" : device;
            byId("currentInstances").replaceChildren(...known.filter(x=>x.device!=="default").map(x=>{
                const b=document.createElement("button"); b.className="profile-entry"+(x.device===device?" is-active":"");
                b.textContent=[x.device,x.state,x.brawler,x.remaining+" в очереди"].filter(Boolean).join(" · ");
                b.onclick=()=>{sessionStorage.setItem("cpyla.device",x.device);location.reload();};return b;
            }));
        }
        const providers = [...new Set(Object.values(r.models || {}).map(m => m.provider))].join(" + ");
        const parts = [r.state, r.brawler, r.match ? "Матч " + r.match : "", (r.strategy || "").replace(".pyla",""), providers, r.is_running && Number.isFinite(r.age_ms) ? Math.round(r.age_ms) + " мс" : "", r.last_error];
        byId("deviceState").textContent = parts.filter(Boolean).join(" · ") || "Ожидание";
        byId("deviceState").title = byId("deviceState").textContent;
        if (byId("diagnostics")) byId("diagnostics").textContent = JSON.stringify(known, null, 2);
    };
    const refresh = async () => {
        await show();
        const devices = await fetchJSON("/api/adb/devices");
        online = devices.devices.map(x => x.serial);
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
    const fields = {
        predictive_aim:"Упреждение выстрела", pathfinding:"Поиск пути", game_objects:"Мяч, кубы и объекты", tracking:"Сглаживание скорости", camera_compensation:"Компенсация движения камеры", unstuck:"Выход из тупика с компенсацией камеры", break_seconds:"Перерыв после матча, с", target_lock:"Удержание цели", objectives:"Безопасный подбор кубов в Showdown", nvdec:"Декодирование NVDEC", pixels_per_second:"Скорость, пикселей/с · оценка", latency_ms:"Задержка, мс · оценка", max_age_ms:"Предельный возраст кадра, мс", left:"Боковые поля, пикселей с каждого края", top:"Поля сверху и снизу, пикселей", menu:"Разрешить действия в распознанном лобби", confirmed:"Подтверждаю раскладку кнопок"
    };
    const apiFor = async (id, cmd) => {
        const response = await fetch("/api/runtime/" + cmd,{method:"POST",headers:{"X-Device":id,"X-Pyla-UI-Token":UI_API_TOKEN}});
        const result = await response.json();
        if (!response.ok) throw Error(id + " · " + result.message);
    };
    byId("profileOpen").onclick = async () => {
        try {
            const profile = await fetchJSON("/api/settings/native");
            profile.estimate_trophies ??= false;
            const buttons = await fetchJSON("/api/settings/buttons");
            const field = ([k,label]) => '<label>' + label + '<input name="' + k + '" ' + (typeof profile[k] === "boolean" ? 'type="checkbox" ' + (profile[k] ? "checked" : "") : 'type="number" min="0" required value="' + Number(profile[k]) + '"') + '></label>';
            const coords = Object.entries(buttons).filter(([k,v])=>v.length===2 && typeof v[0] === "number").map(([k,v]) => '<label>' + escapeHtml(k) + '<span><input aria-label="X" type="number" min="0" max="1919" name="x-' + escapeHtml(k) + '" value="'+ Number(v[0]) +'"> <input aria-label="Y" type="number" min="0" max="1079" name="y-' + escapeHtml(k) + '" value="'+ Number(v[1]) +'"></span></label>').join("");
            dialog.innerHTML = '<form><h3>Профиль · ' + escapeHtml(device) + '</h3><small>Параметры применяются со следующего запуска сессии. Для ввода выберите serial и сверьте координаты с раскладкой в игре. Автоматический выбор бойца и результаты требуют проверки в тренировке.</small><fieldset>' + Object.entries({...fields, estimate_trophies: "Оценивать кубки по формуле оригинала"}).map(field).join("") + '</fieldset><details><summary>Калибровка · координаты в 1920 × 1080</summary>' + coords + '</details><details><summary>Диагностика всех устройств</summary><pre id="diagnostics"></pre></details><div class="group"><button class="btn btn-primary" type="submit">Сохранить</button><button type="button" class="btn" id="cancelDevice">Закрыть без сохранения</button><button type="button" class="btn" id="downloadProfile">Экспорт</button><label class="btn">Импорт JSON<input type="file" id="importProfile" accept=".json" hidden></label></div><div class="group"><select id="cloneFrom" aria-label="Исходный профиль"></select><button class="btn" id="cloneDevice" type="button">Скопировать настройки</button></div><small>Групповые команды для всех активных устройств</small><div class="group"><button type="button" class="btn" data-cmd="pause">Пауза всем</button><button type="button" class="btn" data-cmd="start">Продолжить всем</button><button type="button" class="btn" data-cmd="stop">Остановить всех</button></div><output></output></form>';
            const form = dialog.querySelector("form");
            const warn = e => form.querySelector("output").textContent = e.message;
            byId("cancelDevice").onclick=()=>dialog.close();
            for(const id of new Set(["default",...online,...known.map(s=>s.device)])) if(id!==device)byId("cloneFrom").add(new Option(id,id));
            byId("cloneDevice").onclick=async()=>{try{await fetchJSON("/api/profile/clone",json("POST",{source:byId("cloneFrom").value}));location.reload();}catch(e){warn(e);}};
            byId("importProfile").onchange=async e=>{try{
                const file=e.target.files[0]; if(!file || file.size>950000)throw Error("Размер файла до 950 КБ");
                const data=JSON.parse(await file.text());
                if(confirm("Заменить настройки и очередь выбранного устройства из файла?")){await fetchJSON("/api/profile/import",json("POST",data));location.reload();}
            }catch(e){warn(e);}};
            byId("downloadProfile").onclick=async()=>{try{
                const data = await fetchJSON("/api/profile/export");
                const link = document.createElement("a");
                link.href=URL.createObjectURL(new Blob([JSON.stringify(data,null,2)],{type:"application/json"}));
                link.download="CPyla-profile.json";link.click();setTimeout(()=>URL.revokeObjectURL(link.href),1000);
            }catch(e){warn(e);}};
            dialog.querySelectorAll("[data-cmd]").forEach(b=>b.onclick=async()=>{
                try {await show();await Promise.all(known.filter(x=>x.is_running&&(b.dataset.cmd!=="start"||x.state==="paused")).map(x=>apiFor(x.device,b.dataset.cmd)));await show();}catch(e){warn(e);}
            });
            form.onsubmit=async e=>{
                e.preventDefault();
                try{
                    const values={};
                    for(const k of Object.keys(fields)){const input=form.elements.namedItem(k);values[k]=input.type==="checkbox"?input.checked:Number(input.value);}
                    for(const k in buttons)if(form.elements.namedItem("x-"+k))buttons[k]=["x-","y-"].map(prefix=>Number(form.elements.namedItem(prefix+k).value));
                    await fetchJSON("/api/settings/buttons",json("PUT",buttons));
                    await fetchJSON("/api/settings/native",json("PUT",values));
                    dialog.close();showToast("Профиль сохранён");
                }catch(ex){warn(ex);}
            };
            dialog.showModal();await show();
        } catch(e) {error(e);}
    };
    refresh().catch(error);
    setInterval(()=>{if(!document.hidden)show().catch(()=>{byId("deviceState").textContent="Ядро недоступно. Запустите CPyla.exe повторно.";});},1800);
})();
