// ui.js -- Bausteine der Oberfläche: Elemente, Symbole, Listen, Bereiche am
// rechten Rand, Meldungen. Texte kommen nie über innerHTML hinein, denn
// Dateinamen und Protokolleinträge sind fremde Daten.
(function () {
    "use strict";
    const ui = window.ui = {};

    const h = ui.h = function (tag, attrs, ...kids) {
        const e = document.createElement(tag);
        for (const k in attrs || {}) {
            const v = attrs[k];
            if (v === undefined || v === null || v === false) continue;
            if (k.startsWith("on")) e.addEventListener(k.slice(2), v);
            else if (k === "class") e.className = v;
            else if (k in e && k !== "list" && typeof v !== "string") e[k] = v;
            else e.setAttribute(k, v === true ? "" : v);
        }
        ui.put(e, kids);
        return e;
    };
    ui.put = (e, kids) => { for (const k of [kids].flat(3)) if (k !== null && k !== undefined && k !== false) e.append(k); return e; };
    ui.fill = (e, ...kids) => { e.replaceChildren(); return ui.put(e, kids); };

    // Eigene Symbole, 16er-Raster, nur Striche
    const ICONS = {
        overview: "M2 3h12v9H2zM6 15h4M8 12v3", files: "M1.5 4h5l1.5 2h6.5v7.5h-13z", services: "M8 5.5a2.5 2.5 0 1 0 0 5 2.5 2.5 0 0 0 0-5zM8 1.5v2M8 12.5v2M1.5 8h2M12.5 8h2M3.4 3.4l1.4 1.4M11.2 11.2l1.4 1.4M12.6 3.4l-1.4 1.4M4.8 11.2l-1.4 1.4",
        events: "M3 1.5h10v13H3zM5.5 5h5M5.5 8h5M5.5 11h3", processes: "M1.5 9h3l2-6 3 10 2-4h3", users: "M8 8a3 3 0 1 0 0-6 3 3 0 0 0 0 6zM2.5 14.5c0-3 2.5-4.5 5.5-4.5s5.5 1.500 5.500 4.500",
        updates: "M13.500 8a5.500 5.500 0 1 1-1.800-4M13.500 1.500v3h-3", storage: "M2 4c0-1.400 2.700-2.300 6-2.300s6 .900 6 2.300-2.700 2.300-6 2.300S2 5.400 2 4zM2 4v8c0 1.400 2.700 2.300 6 2.300s6-.900 6-2.300V4M2 8c0 1.400 2.700 2.300 6 2.300s6-.900 6-2.300",
        network: "M6 1.500h4v3.500H6zM1.500 11h4v3.500h-4zM10.500 11h4v3.500h-4zM8 5v3M3.500 11V8h9v3", tasks: "M8 1.500a6.500 6.500 0 1 0 0 13 6.500 6.500 0 0 0 0-13zM8 4.500V8l2.500 1.500", apps: "M2 2h5v5H2zM9 2h5v5H9zM2 9h5v5H2zM9 9h5v5H9z",
        terminal: "M1.500 2.500h13v11h-13zM4 6l2 2-2 2M8 10.500h4", directory: "M3 1.500h10.500v13H3zM1.500 4.500H4M1.500 8H4M1.500 11.500H4M8.500 7a1.500 1.500 0 1 0 0-3 1.500 1.500 0 0 0 0 3zM6 11c0-1.500 1-2.300 2.500-2.300S11 9.500 11 11",
        add: "M8 2.500v11M2.500 8h11", remove: "M3 4.500h10M6 4.500v-2h4v2M4.500 4.500l.5 9.500h6l.5-9.500M7 7v4.500M9 7v4.500", start: "M4 2.500v11l9-5.500z", stop: "M3.500 3.500h9v9h-9z", refresh: "M13.500 8a5.500 5.500 0 1 1-1.800-4M13.500 1.500v3h-3",
        restart: "M2.500 8a5.500 5.500 0 1 0 1.800-4M2.500 1.500v3h3", power: "M8 1.500v6M4.500 3.700a5.500 5.500 0 1 0 7 0", edit: "M2.500 13.500l.7-3 7.600-7.600 2.300 2.300-7.600 7.600z", key: "M10.500 1.500a4 4 0 1 0 0 8 4 4 0 0 0 0-8zM7.700 8.300L2 14M4 12l1.500 1.500", up: "M8 13.500v-11M3.500 7L8 2.500 12.500 7",
        down: "M8 2v8.500M4 7l4 4 4-4M2.500 14h11", upload: "M8 11V2.500M4 6l4-4 4 4M2.500 14h11", lock: "M3.500 7h9v7h-9zM5.500 7V4.500a2.500 2.500 0 0 1 5 0V7", home: "M2 7.500L8 2l6 5.500M3.500 6.500V14h9V6.500", exit: "M6.500 2.500h-4v11h4M6 8h8M11 5l3 3-3 3", server: "M2.500 2h11v5h-11zM2.500 9h11v5h-11zM5 4.500h.1M5 11.500h.1", copy: "M5 5h8.500v9H5zM5 11H2.500V2H11v3" };
    ui.icon = function (name) {
        const ns = "http://www.w3.org/2000/svg", s = document.createElementNS(ns, "svg"), p = document.createElementNS(ns, "path");
        s.setAttribute("viewBox", "0 0 16 16"); s.setAttribute("aria-hidden", "true");
        p.setAttribute("d", ICONS[name] || ICONS.apps); p.setAttribute("fill", "none"); p.setAttribute("stroke", "currentColor"); p.setAttribute("stroke-width", "1.2");
        s.append(p);
        return s;
    };

    // ---- Meldungen --------------------------------------------------------
    let toasts = null;
    ui.toast = function (text, bad) {
        if (!toasts) { toasts = h("div", { class: "toasts", role: "status", "aria-live": "polite" }); document.body.append(toasts); }
        const t = h("div", { class: "toast" + (bad ? " bad" : "") }, h("p", null, text), h("button", { "aria-label": "Meldung schließen", onclick: () => t.remove() }, "×"));
        toasts.append(t);
        if (!bad) setTimeout(() => t.remove(), 6000);
    };
    ui.message = function (ex) {
        const P = { "access-denied": "Zugriff verweigert. Dafür brauchen Sie Administratorrechte.", "not-found": "Der Befehl oder die Datei wurde nicht gefunden.", "unknown-hostkey": "Der Schlüssel dieses Servers ist unbekannt. Verbinden Sie sich einmal mit ssh, um ihn zu bestätigen.",
                    "unknown-host": "Der Schlüssel dieses Servers ist unbekannt. Verbinden Sie sich einmal mit ssh, um ihn zu bestätigen.", "authentication-failed": "Die Anmeldung wurde abgelehnt. Benutzername und Kennwort müssen auf beiden Servern gleich sein, oder es muss ein SSH-Schlüssel hinterlegt sein.",
                    "no-cockpit": "Auf diesem Server ist Cockpit nicht installiert (Paket cockpit-bridge).", "no-host": "Der Server ist nicht erreichbar.", "disconnected": "Die Verbindung wurde getrennt.", "terminated": "Die Verbindung wurde getrennt." };
        return P[ex && ex.problem] || (ex && ex.message) || (ex && ex.problem ? "Die Verbindung ist fehlgeschlagen (" + ex.problem + ")." : String(ex));
    };
    ui.fail = ex => ui.toast(ui.message(ex), true);

    // ---- Bereich am rechten Rand -----------------------------------------------
    // fields: [{ name, label, type, value, options, note, check }]; run(werte)
    // liefert ein Versprechen. Ergebnis: true, wenn ausgeführt.
    ui.panel = function (opts) {
        return new Promise(resolve => {
            const before = document.activeElement, inputs = {}, error = h("p", { class: "error", role: "alert", hidden: true });
            const ok = h("button", { class: "btn primary", type: "submit" }, opts.ok || "OK"), cancel = h("button", { class: "btn", type: "button", onclick: () => close(false) }, "Abbrechen");
            const rows = (opts.fields || []).map(f => {
                let i;
                if (f.type === "select") i = h("select", { class: "field" }, f.options.map(o => h("option", { value: o[0], selected: o[0] === f.value }, o[1])));
                else if (f.type === "check") i = h("input", { type: "checkbox", checked: !!f.value });
                else i = h("input", { class: "field", list: f.list ? "liste-" + f.name : null, type: f.type || "text", value: f.value || "", autocomplete: f.type === "password" ? "new-password" : "off", spellcheck: "false" });
                inputs[f.name] = i;
                return f.type === "check" ? h("label", { class: "check" }, i, f.label) : h("label", null, h("span", null, f.label), i, f.list && h("datalist", { id: "liste-" + f.name }, f.list.map(o => h("option", { value: o[0] }, o[1]))), f.note && h("small", { class: "note" }, f.note));
            });
            const form = h("form", { class: "panel", role: "dialog", "aria-modal": "true", "aria-label": opts.title,
                onsubmit: ev => {
                    ev.preventDefault();
                    const v = {};
                    for (const k in inputs) v[k] = inputs[k].type === "checkbox" ? inputs[k].checked : inputs[k].value;
                    const problem = opts.check && opts.check(v);
                    error.hidden = true;
                    if (problem) { error.textContent = problem; error.hidden = false; return; }
                    ok.disabled = true;
                    Promise.resolve().then(() => opts.run ? opts.run(v) : v).then(() => close(true), ex => { ok.disabled = false; error.textContent = ui.message(ex); error.hidden = false; });
                },
                onkeydown: ev => {
                    if (ev.key === "Escape") { ev.stopPropagation(); close(false); }
                    if (ev.key !== "Tab") return;       // im Bereich bleiben
                    const f = [...form.querySelectorAll("input,select,button,textarea")].filter(x => !x.disabled);
                    if (ev.shiftKey && document.activeElement === f[0]) { ev.preventDefault(); f[f.length - 1].focus(); } else if (!ev.shiftKey && document.activeElement === f[f.length - 1]) { ev.preventDefault(); f[0].focus(); }
                } },
                h("h2", null, opts.title), h("div", { class: "body" }, (opts.text ? [opts.text].flat() : []).map(t => typeof t === "string" ? h("p", { class: "note" }, t) : t), rows, error), h("div", { class: "foot" }, ok, cancel));
            const shade = h("div", { class: "shade", onclick: () => close(false) });
            function close(r) { shade.remove(); form.remove(); if (before && before.focus) before.focus(); resolve(r); }
            document.body.append(shade, form);
            (Object.values(inputs)[0] || (opts.danger ? cancel : ok)).focus();
        });
    };
    ui.confirm = (title, text, ok, run) => ui.panel({ title, text, ok, run, danger: true });

    // ---- Liste mit Befehlsleiste, Suche, Sortierung, Auswahl -----------------------
    // opts: { columns: [{ title, get, show, cls, sort }], commands: [{ icon, label, on(rows), run(rows) }],
    //         key(row), empty, detail(row), search(row), open(row), multi, extra: [Elemente] }
    ui.list = function (opts) {
        let rows = [], shown = [], selected = new Set(), last = null, sort = opts.sort || 0, desc = !!opts.desc;
        const body = h("tbody"), count = h("span", { class: "count" }), detail = h("div", { class: "detail", hidden: true });
        const search = h("input", { class: "search", type: "search", placeholder: "Suchen", "aria-label": "Liste durchsuchen", oninput: () => draw() });
        const buttons = (opts.commands || []).map(c => { const b = h("button", { onclick: () => c.run(chosen()) }, ui.icon(c.icon), c.label); b.cmd = c; return b; });
        const heads = opts.columns.map((c, i) => h("th", { class: c.cls, scope: "col" }, h("button", { onclick: () => { desc = sort === i ? !desc : !!c.descFirst; sort = i; draw(); } }, c.title)));
        const chosen = () => rows.filter(r => selected.has(opts.key(r)));
        const LIMIT = 1000;
        function select(k, ev) {
            if (opts.multi && ev && (ev.ctrlKey || ev.metaKey)) { if (selected.has(k)) selected.delete(k); else selected.add(k); } else if (opts.multi && ev && ev.shiftKey && last !== null) {
                const a = shown.findIndex(r => opts.key(r) === last), b = shown.findIndex(r => opts.key(r) === k);
                if (a >= 0 && b >= 0) selected = new Set(shown.slice(Math.min(a, b), Math.max(a, b) + 1).map(opts.key));
            } else selected = new Set([k]);
            if (!(ev && ev.shiftKey)) last = k;
            mark();
        }
        function mark() {
            for (const tr of body.children) { const on = selected.has(tr.dataset.key); tr.classList.toggle("on", on); tr.setAttribute("aria-selected", on); }
            const c = chosen();
            for (const b of buttons) b.disabled = !!(b.cmd.on && !b.cmd.on(c));
            if (opts.detail) { const d = c.length === 1 && opts.detail(c[0]); detail.hidden = !d; if (d) ui.fill(detail, d); }
        }
        function draw() {
            const q = search.value.trim().toLowerCase(), col = opts.columns[sort];
            const text = r => opts.search ? opts.search(r) : opts.columns.map(c => c.get(r)).join(" ");
            shown = rows.filter(r => !q || String(text(r)).toLowerCase().includes(q));
            const val = col.sort || col.get;
            shown.sort((a, b) => { const x = val(a), y = val(b); const n = typeof x === "number" && typeof y === "number" ? x - y : String(x).localeCompare(String(y), "de", { numeric: true }); return desc ? -n : n; });
            heads.forEach((th, i) => th.setAttribute("aria-sort", i === sort ? (desc ? "descending" : "ascending") : "none"));
            heads.forEach((th, i) => { th.firstChild.textContent = opts.columns[i].title + (i === sort ? (desc ? " ↓" : " ↑") : ""); });
            ui.fill(body, shown.slice(0, LIMIT).map(r => {
                const k = opts.key(r);
                return h("tr", { "data-key": k, tabIndex: 0, onclick: ev => { if (ev.shiftKey) getSelection().removeAllRanges(); select(k, ev); }, ondblclick: () => opts.open && opts.open(r),
                    onkeydown: ev => {
                        const t = ev.currentTarget;
                        if (ev.target !== t) return;
                        if (ev.key === "ArrowDown" && t.nextSibling) { ev.preventDefault(); t.nextSibling.focus(); } else if (ev.key === "ArrowUp" && t.previousSibling) { ev.preventDefault(); t.previousSibling.focus(); } else if (ev.key === " ") { ev.preventDefault(); select(k, ev); } else if (ev.key === "Enter") { select(k); if (opts.open) opts.open(r); }
                    } }, opts.columns.map(c => h("td", { class: c.cls }, c.show ? c.show(r) : c.get(r))));
            }));
            if (!shown.length) body.append(h("tr", { "data-key": "" }, h("td", { colspan: String(opts.columns.length), class: "empty" }, q ? "Keine Treffer für \"" + search.value.trim() + "\"." : opts.empty || "Keine Einträge.")));
            count.textContent = shown.length + " Element" + (shown.length === 1 ? "" : "e") + (shown.length > LIMIT ? ", die ersten " + LIMIT + " angezeigt" : "");
            mark();
        }
        const el = [h("div", { class: "commands" }, buttons, h("span", { class: "fill" }), opts.extra, count, search), h("div", { class: "grid" }, h("table", null, h("thead", null, h("tr", null, heads)), body)), detail];
        return { el, set(r) { rows = r; const keys = new Set(r.map(opts.key)); selected = new Set([...selected].filter(k => keys.has(k))); draw(); }, chosen, refresh: mark, clear() { search.value = ""; } };
    };

    // ---- Register --------------------------------------------------------------------
    ui.tabs = function (items, start) {
        const page = h("div"), bar = h("div", { class: "tabs", role: "tablist" });
        page.style.display = "contents";
        const show = i => { [...bar.children].forEach((b, n) => { b.classList.toggle("on", n === i); b.setAttribute("aria-selected", n === i); }); ui.fill(page, items[i][1]()); };
        items.forEach((t, i) => bar.append(h("button", { role: "tab", onclick: () => show(i) }, t[0])));
        show(start || 0);
        return [bar, page];
    };

    // ---- Verlaufsdiagramm ----------------------------------------------------------------
    ui.chart = function (title, colors, max) {
        const c = h("canvas"), now = h("div", { class: "now" }, "–"), sub = h("div", { class: "sub" }, " "), data = colors.map(() => []);
        const el = h("section", { class: "chart" }, h("h3", null, title), now, sub, c);
        c.setAttribute("role", "img");
        function draw() {
            const w = c.clientWidth, hgt = c.clientHeight, r = window.devicePixelRatio || 1;
            if (!w) return;
            c.width = w * r; c.height = hgt * r;
            const g = c.getContext("2d");
            g.scale(r, r);
            g.strokeStyle = "#edebe9";
            for (let i = 0; i <= 4; i++) { const y = Math.round(i * (hgt - 1) / 4) + .5; g.beginPath(); g.moveTo(0, y); g.lineTo(w, y); g.stroke(); }
            const top = max || Math.max(1024, ...data.flat()) * 1.15;
            data.forEach((d, n) => {
                if (d.length < 2) return;
                const x = i => w - (d.length - 1 - i) * w / 59, y = v => hgt - 1 - Math.min(1, v / top) * (hgt - 2);
                g.beginPath();
                d.forEach((v, i) => i ? g.lineTo(x(i), y(v)) : g.moveTo(x(i), y(v)));
                g.strokeStyle = colors[n]; g.lineWidth = 1.5; g.stroke();
                if (n === 0) { g.lineTo(w, hgt); g.lineTo(x(0), hgt); g.globalAlpha = .12; g.fillStyle = colors[n]; g.fill(); g.globalAlpha = 1; }
            });
        }
        return { el, push(values, text, small) { values.forEach((v, i) => { if (v !== null && isFinite(v)) { data[i].push(v); if (data[i].length > 60) data[i].shift(); } }); now.textContent = text; sub.textContent = small || " "; c.setAttribute("aria-label", title + ": " + text); draw(); } };
    };
})();
