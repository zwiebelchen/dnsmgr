// app.js -- Rahmen: Kopfzeile, Liste der Verbindungen, Werkzeugleiste,
// Administratorzugriff. Adresse: #/server/<name>/<werkzeug>
(function () {
    "use strict";
    const h = ui.h, app = document.getElementById("app"), CONFIG = "ice2k/admin-center.json";
    let home = "", me = {}, config = { servers: [] }, own = "", current = "localhost", epoch = 0;
    const hosts = {};
    const states = {};      // je Server und Werkzeug, z.B. der geöffnete Ordner

    const store = () => cockpit.file(home + "/.config/" + CONFIG, { syntax: JSON });
    const save = () => cockpit.spawn(["mkdir", "-p", "-m", "700", home + "/.config/ice2k"]).then(() => store().replace(config));
    const go = (host, tool) => { location.hash = host === null ? "#/" : "#/server/" + encodeURIComponent(host) + "/" + tool; };
    const validHost = n => /^(?:[A-Za-z0-9_][A-Za-z0-9_.-]*@)?[A-Za-z0-9][A-Za-z0-9.-]*(?::\d{1,5})?$/.test(n);

    // Cockpits Versprechen melden Fehler aus then() nicht weiter, echte schon
    const native = p => new Promise((resolve, reject) => p.then(resolve, reject));

    function header(server) {
        return h("header", { class: "top" }, h("button", { class: "brand", onclick: () => go(null) }, "Admin Center"), h("button", { class: "where", onclick: () => go(null) }, ui.icon("server"), server ? "Server-Manager" : "Alle Verbindungen"), h("span", { class: "fill" }),
            h("button", { onclick: askAdmin, title: hosts[current].admin ? "Administratorzugriff ist aktiv" : "Administratorzugriff anfordern" }, ui.icon("lock"), hosts[current].admin ? "Administrator" : "Eingeschränkt"),
            h("button", { onclick: () => cockpit.logout(true), title: "Abmelden" }, ui.icon("exit"), me.name || ""));
    }

    // ---- Administratorzugriff über Cockpits eigenen Dienst ------------------
    // Er gilt je Server: hosts[name] = { admin, superuser }
    async function askAdmin() {
        const at = hosts[current], superuser = at && at.superuser;
        if (!superuser) return;
        if (at.admin) { if (await ui.confirm("Administratorzugriff beenden", "Danach sehen Sie nur noch, was Ihr Konto ohne besondere Rechte sehen darf.", "Beenden", () => superuser.Stop())) await checkAdmin(current, true); return; }
        const onPrompt = async (ev, message, prompt, def, echo, error) => {
            let answer = null;
            const ok = await ui.panel({ title: "Administratorzugriff", text: [/try again/i.test(message + error) ? "Das Kennwort war falsch. Versuchen Sie es noch einmal." : "Mit Administratorzugriff können Sie diesen Server verändern."],
                fields: [{ name: "pw", label: !prompt || /password|kennwort|passwort/i.test(prompt) ? "Ihr Kennwort auf " + (current === "localhost" ? own : current) : prompt, type: echo ? "text" : "password" }], ok: "Anmelden", run: v => { answer = v.pw; } });
            if (ok) superuser.Answer(answer); else superuser.Stop();
        };
        superuser.addEventListener("Prompt", onPrompt);
        try { await superuser.Start(superuser.Bridges && superuser.Bridges[0] || "sudo"); } catch (ex) { ui.fail(ex); }
        superuser.removeEventListener("Prompt", onPrompt);
        await checkAdmin(current, true);
    }
    async function checkAdmin(host, redraw) {
        const at = hosts[host] = hosts[host] || {}, o = host === "localhost" ? {} : { host };
        if (!at.superuser) { at.superuser = cockpit.dbus(null, Object.assign({ bus: "internal" }, o)).proxy("cockpit.Superuser", "/superuser"); await at.superuser.wait().catch(() => {}); }
        const was = at.admin;
        try { at.admin = (await cockpit.spawn(["id", "-u"], Object.assign({ superuser: "require", err: "ignore" }, o))).trim() === "0"; } catch (ex) { at.admin = false; }
        if (redraw && was !== at.admin) route();
    }
    // Verbindung herstellen, falls sie nicht (mehr) besteht
    async function join(host) {
        if (host === "localhost") return true;
        const fresh = await remote.connect(host, home, me.name);
        if (fresh && (!hosts[host] || !hosts[host].superuser || !hosts[host].superuser.valid)) { delete hosts[host]; await checkAdmin(host); }
        return fresh;
    }

    // ---- Alle Verbindungen ---------------------------------------------------
    function connections() {
        const rows = [{ host: "", name: own, note: "Dieser Server" }].concat(config.servers.map(s => ({ host: s.host, name: s.host, note: s.note || "" })));
        const list = ui.list({ key: r => "s" + r.host, open: r => go(r.host || "localhost", "overview"), columns: [{ title: "Name", get: r => r.name, show: r => h("a", { onclick: () => go(r.host || "localhost", "overview") }, r.name) }, { title: "Typ", get: () => "Server" }, { title: "Beschreibung", get: r => r.note }],
            commands: [{ icon: "add", label: "Hinzufügen", run: () => ui.panel({ title: "Server hinzufügen", ok: "Hinzufügen", text: "Der Server braucht SSH und das Paket cockpit-bridge. Beim ersten Verbinden bestätigen Sie seinen Schlüssel und melden sich an.", fields: [{ name: "host", label: "Servername", note: "Name oder Adresse, bei Bedarf mit benutzer@ davor und :port dahinter" }, { name: "note", label: "Beschreibung" }],
                    check: v => !validHost(v.host.trim()) ? "Geben Sie einen gültigen Servernamen ein." : config.servers.some(s => s.host === v.host.trim()) ? "Dieser Server steht schon in der Liste." : "",
                    run: v => { config.servers.push({ host: v.host.trim(), note: v.note.trim() }); return save(); } }).then(ok => ok && route()) },
                { icon: "server", label: "Verbinden", on: r => r.length === 1, run: r => go(r[0].host || "localhost", "overview") },
                { icon: "remove", label: "Entfernen", on: r => r.length === 1 && r[0].host, run: r => ui.confirm("Verbindung entfernen", "\"" + r[0].host + "\" verschwindet aus dieser Liste. Am Server selbst ändert sich nichts.", "Entfernen", () => { config.servers = config.servers.filter(s => s.host !== r[0].host); return save(); }).then(ok => ok && route()) }] });
        list.set(rows);
        document.title = "Admin Center";
        current = "localhost";
        ui.fill(app, header(false), h("main", { class: "content" }, h("h2", null, "Alle Verbindungen"), list.el));
    }

    // ---- Ein Server ---------------------------------------------------------------
    function server(host, id) {
        const mine = ++epoch, alive = () => mine === epoch, timers = [];
        const tool = tools.find(t => t.id === id) || tools[0], far = host === "localhost" ? null : host, label = far || own;
        const progress = h("div", { class: "progress" });
        let busy = 0;
        const opts = o => Object.assign({ superuser: "try" }, far ? { host: far } : {}, o);
        const run = (args, o) => { o = o || {}; const options = opts({ err: "message", environ: ["LC_ALL=C.UTF-8"] });
            if (o.admin === true) options.superuser = "require";
            else if (o.admin === false) delete options.superuser;
            const p = cockpit.spawn(args, options); if (o.input !== undefined) p.input(o.input); return native(p); };
        const key = host + "/" + tool.id;
        const S = { host: far, label, opts, run, alive, state: states[key] = states[key] || {}, script: (text, args, input) => run(["sh", "-c", text, "sh"].concat(args || []), { input }), bytes: (text, args) => native(cockpit.spawn(["sh", "-c", text, "sh"].concat(args || []), opts({ err: "message", environ: ["LC_ALL=C.UTF-8"], binary: true }))).then(b => new TextDecoder().decode(b)), reload: () => route(),
            every(ms, fn) { const loop = () => { if (!alive()) return; if (document.hidden) { timers.push(setTimeout(loop, ms)); return; } Promise.resolve(fn()).catch(() => {}).then(() => { if (alive()) timers.push(setTimeout(loop, ms)); }); }; timers.push(setTimeout(loop, ms)); },
            busy(p) { progress.classList.toggle("on", !!++busy); const end = () => progress.classList.toggle("on", !!--busy); p.then(end, end); return p; } };
        const nav = h("nav", { "aria-label": "Tools" }), fillNav = q => ui.fill(nav, tools.filter(t => t.title.toLowerCase().includes(q)).map(t => h("a", { href: "#/server/" + encodeURIComponent(host) + "/" + t.id, class: t === tool ? "on" : "", "aria-current": t === tool ? "page" : null }, ui.icon(t.icon), t.title)));
        fillNav("");
        const side = h("aside", { class: "tools shut" }, h("div", { class: "head" }, h("button", { class: "btn", onclick: () => side.classList.toggle("shut") }, "Tools")), h("input", { class: "search", type: "search", placeholder: "Tools durchsuchen", "aria-label": "Tools durchsuchen", oninput: ev => fillNav(ev.target.value.trim().toLowerCase()) }), nav);
        const content = h("main", { class: "content" });
        document.title = label + " – " + tool.title;
        ui.fill(app, header(true), h("div", { class: "server" }, h("h1", null, label)), hosts[host].admin === false && h("div", { class: "banner" }, "Sie sind ohne Administratorrechte angemeldet. Vieles lässt sich nur ansehen.", h("button", { class: "btn", onclick: askAdmin }, "Administratorzugriff")), progress, h("div", { class: "main" }, side, content));
        try { ui.put(content, tool.open(S)); } catch (ex) { ui.fail(ex); console.error(ex); }
    }

    async function route() {
        const mine = ++epoch, m = /^#\/server\/([^/]+)(?:\/(\w+))?/.exec(location.hash);
        let host = null;
        try { host = m && decodeURIComponent(m[1]); } catch (ex) { /* kaputte Adresse: Startseite */ }
        // Nur Server aus der eigenen Liste: Ein fremder Link soll keine Anmeldung auslösen
        if (host && host !== "localhost" && !config.servers.some(s => s.host === host)) host = null;
        if (host) {
            let ok = false;
            try { ok = await join(host); } catch (ex) { ui.fail(ex); }
            if (mine !== epoch) return;
            if (ok) { current = host; server(host, m[2]); } else go(null);
        } else connections();
        remote.sweep();
    }

    cockpit.transport.wait(async () => {
        try {
            me = await cockpit.user(); home = me.home;
            own = (await cockpit.spawn(["hostname"])).trim();
            config = Object.assign({ servers: [] }, await store().read().catch(() => null));
            await checkAdmin("localhost");
        } catch (ex) { ui.fail(ex); }
        window.addEventListener("hashchange", route);
        route();
    });
})();
