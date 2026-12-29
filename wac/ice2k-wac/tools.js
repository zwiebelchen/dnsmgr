// tools.js -- die Werkzeuge. Jedes ist { id, title, icon, open(S) } und gibt
// Elemente zurück. S bündelt alles für den gewählten Server:
//   S.run([befehl, ...], {input})   als Administrator, liefert die Ausgabe
//   S.script(text, [argumente])     dasselbe mit sh
//   S.bytes(text, [argumente])    für Ausgaben mit Nullzeichen, die ein Textkanal ersetzt
//   S.reload()                      Werkzeug neu öffnen
//   S.every(ms, fn)                 wiederholen, bis das Werkzeug verlassen wird
//   S.busy(versprechen)             Fortschrittsbalken
(function () {
    "use strict";
    const h = ui.h, tools = window.tools = [];
    const TITLE = t => h("h2", null, t);
    const when = ms => new Date(ms).toLocaleString("de-DE", { day: "2-digit", month: "2-digit", year: "numeric", hour: "2-digit", minute: "2-digit", second: "2-digit" });
    const one = r => r.length === 1, some = r => r.length > 0;

    // Liste füllen; Fehler als Meldung, nicht als leere Liste
    function load(S, list, get) {
        const go = () => S.busy(get()).then(r => { if (S.alive()) list.set(r); }, ex => { if (S.alive()) ui.fail(ex); });
        go();
        return go;
    }
    // Länger laufende Paketaufgaben als eigener systemd-Dienst: Wer den Browser
    // schließt, bricht damit keine halbfertige Installation ab.
    async function packageJob(S, title, command) {
        const unit = "ice2k-wac-pakete";
        const out = h("pre"), state = h("p", { class: "note" }, "Wird ausgeführt ...");
        await S.run(["systemd-run", "--quiet", "--collect", "--unit=" + unit, "--property=Type=exec", "--setenv=DEBIAN_FRONTEND=noninteractive", "--setenv=LC_ALL=C.UTF-8"].concat(command));
        const since = Math.floor(Date.now() / 1000) - 5;
        let done = false;
        const poll = async () => {
            const active = (await S.script("systemctl is-active \"$1\" || true", [unit])).trim();
            const log = await S.script("journalctl -u \"$1\" -o cat --no-pager --since \"@$2\"", [unit, String(since)]);
            out.textContent = log; out.scrollTop = out.scrollHeight;
            if (active === "active" || active === "activating") return;
            done = true;
            // --collect vergisst das Ergebnis; systemd vermerkt Fehlschläge im Protokoll
            const bad = /Failed with result|status=[1-9]/.test(log);
            state.textContent = bad ? "Fehlgeschlagen. Einzelheiten stehen unten." : "Abgeschlossen.";
            ui.toast(title + (bad ? ": fehlgeschlagen." : ": abgeschlossen."), bad);
        };
        const t = setInterval(() => { if (done) clearInterval(t); else poll().catch(() => {}); }, 1500);
        return h("div", { class: "detail" }, h("h3", null, title), state, out);
    }

    // ---- Übersicht ------------------------------------------------------------
    tools.push({ id: "overview", title: "Übersicht", icon: "overview", open(S) {
        const facts = h("div", { class: "facts" });
        const power = (title, text, args) => ui.confirm(title, text, title, () => S.run(args)).then(ok => ok && ui.toast(title + " wurde ausgelöst. Die Verbindung wird gleich getrennt."));
        const cpu = ui.chart("CPU", ["#0078d4"], 100), mem = ui.chart("Arbeitsspeicher", ["#0078d4"], 100), net = ui.chart("Ethernet", ["#0078d4", "#8a5300"]), disk = ui.chart("Datenträger", ["#0078d4", "#8a5300"]);
        S.busy(S.script("echo @@os; cat /etc/os-release; echo @@host; hostname; echo @@fqdn; hostname -f 2>/dev/null; echo @@kernel; uname -r; echo @@cpu; grep -m1 'model name' /proc/cpuinfo; echo @@cores; nproc; echo @@mem; grep MemTotal /proc/meminfo; echo @@up; cut -d' ' -f1 /proc/uptime; echo @@smb; testparm -s 2>/dev/null | grep -iE '^\\s*(realm|workgroup|server role)'; echo @@disk; df -B1 --output=target,size,avail / | tail -1; echo @@virt; systemd-detect-virt 2>/dev/null; echo @@dmi; cat /sys/class/dmi/id/sys_vendor /sys/class/dmi/id/product_name 2>/dev/null; echo @@reboot; ls /run/reboot-required 2>/dev/null; true")).then(t => {
            const s = core.sections(t), os = core.keyValues(s.os), smb = core.keyValues(s.smb), d = s.disk.trim().split(/\s+/), dc = /active directory domain controller/i.test(smb["server role"] || "");
            const f = (k, v) => v && h("div", null, h("span", null, k), v);
            ui.fill(facts, f("Computername", s.host), f("Domäne", smb.realm ? smb.realm.toLowerCase() + (dc ? " (Domänencontroller)" : "") : smb.workgroup ? smb.workgroup + " (Arbeitsgruppe)" : ""), f("Betriebssystem", os.PRETTY_NAME), f("Kernel", s.kernel),
                f("Installierter Arbeitsspeicher (RAM)", core.size(parseInt((s.mem.match(/\d+/) || [0])[0]) * 1024)), f("Speicherplatz auf / (frei/gesamt)", core.size(d[2]) + " / " + core.size(d[1])), f("Prozessor", (s.cpu.split(":")[1] || "").trim()), f("Logische Prozessoren", s.cores),
                f("Hersteller und Modell", s.dmi.split("\n").filter(Boolean).join(" ")), f("Virtuelle Maschine", s.virt && s.virt !== "none" ? s.virt : "Nein"), f("Betriebszeit (T:hh:mm:ss)", core.duration(s.up)), f("Vollqualifizierter Name", s.fqdn !== s.host && s.fqdn), s.reboot && f("Neustart", h("span", { class: "st-warn" }, "Erforderlich, um Updates abzuschließen")));
            if (s.reboot) facts.lastChild.lastChild.style.display = "inline";
        }, ui.fail);
        let old = null, at = 0;
        const tick = () => S.script("echo @@stat; head -1 /proc/stat; echo @@meminfo; head -5 /proc/meminfo; echo @@netdev; cat /proc/net/dev; echo @@diskstats; cat /proc/diskstats").then(t => {
            const s = core.sample(core.sections(t)), now = Date.now(), dt = (now - at) / 1000;
            if (s.mem) { const u = s.mem.total - s.mem.available; mem.push([100 * u / s.mem.total], Math.round(100 * u / s.mem.total) + " %", core.size(u) + " verwendet, " + core.size(s.mem.available) + " verfügbar"); }
            if (old && dt > 0) {
                const p = core.cpuPercent(old.cpu, s.cpu), rate = (a, b) => Math.max(0, (b - a) / dt);
                if (p !== null) cpu.push([p], Math.round(p) + " %", "Auslastung");
                const rx = rate(old.net.rx, s.net.rx), tx = rate(old.net.tx, s.net.tx), rd = rate(old.disk.read, s.disk.read), wr = rate(old.disk.write, s.disk.write);
                net.push([rx, tx], core.size(rx + tx) + "/s", "Empfangen (blau) " + core.size(rx) + "/s, gesendet (braun) " + core.size(tx) + "/s");
                disk.push([rd, wr], core.size(rd + wr) + "/s", "Lesen (blau) " + core.size(rd) + "/s, Schreiben (braun) " + core.size(wr) + "/s");
            }
            old = s; at = now;
        });
        tick().catch(ui.fail); S.every(2000, tick);
        const b = (icon, text, run) => h("button", { onclick: run }, ui.icon(icon), text);
        return [TITLE("Übersicht"), h("div", { class: "commands" }, b("restart", "Neu starten", () => power("Neu starten", "Alle Benutzer werden getrennt und laufende Dienste unterbrochen. Möchten Sie \"" + S.label + "\" jetzt neu starten?", ["systemctl", "reboot"])),
            b("power", "Herunterfahren", () => power("Herunterfahren", "Der Server ist danach nicht mehr erreichbar und muss vor Ort oder über seine Fernwartung wieder eingeschaltet werden. Möchten Sie \"" + S.label + "\" jetzt herunterfahren?", ["systemctl", "poweroff"])), b("refresh", "Aktualisieren", S.reload)),
            facts, h("div", { class: "charts" }, cpu.el, mem.el, net.el, disk.el)];
    } });

    // ---- Active Directory ----------------------------------------------------------
    tools.push({ id: "directory", title: "Active Directory", icon: "directory", open(S) {
        const SAM = "/var/lib/samba/private/sam.ldb", go = () => reload();
        let all = [], base = "";
        const samba = (args, input) => S.run(["samba-tool"].concat(args), { input: input === undefined ? "" : input }).then(t => t, ex => { throw ex.problem && ex.problem !== "unknown" ? ex : new Error(core.sambaError(ex.message)); });
        const each = (rows, fn) => rows.reduce((p, r) => p.then(() => fn(r)), Promise.resolve());
        const enable = on => rows => S.busy(each(rows, r => samba(["user", on ? "enable" : "disable", r.account]))).then(() => { ui.toast((rows.length === 1 ? "\"" + rows[0].name + "\" wurde" : rows.length + " Konten wurden") + (on ? " aktiviert." : " deaktiviert.")); go(); }, ui.fail);
        const accounts = r => r.length > 0 && r.every(x => x.enabled !== null), user = r => one(r) && r[0].type === "Benutzer", group = r => one(r) && r[0].type === "Gruppe";
        const ous = std => [["", std]].concat(all.filter(x => x.type === "Organisationseinheit").map(x => [core.relativeDn(x.dn), (x.folder ? x.folder + "/" : "") + x.name]).sort((x, y) => x[1].localeCompare(y[1], "de")));
        const pwFields = [{ name: "pw", label: "Kennwort", type: "password" }, { name: "pw2", label: "Kennwort bestätigen", type: "password" }, { name: "must", label: "Benutzer muss Kennwort bei der nächsten Anmeldung ändern", type: "check", value: true }];
        const pwCheck = v => !v.pw ? "Geben Sie ein Kennwort ein." : /\n/.test(v.pw) ? "Das Kennwort enthält ein ungültiges Zeichen." : v.pw !== v.pw2 ? "Die Kennwörter stimmen nicht überein." : "";
        const setPw = (sam, v) => samba(["user", "setpassword", sam].concat(v.must ? ["--must-change-at-next-login"] : []), v.pw + "\n" + v.pw + "\n");
        const done = text => ok => { if (ok) { ui.toast(text); go(); } };
        const newUser = () => ui.panel({ title: "Neuer Benutzer", ok: "Erstellen", fields: [{ name: "given", label: "Vorname" }, { name: "sn", label: "Nachname" }, { name: "sam", label: "Anmeldename", note: "höchstens 20 Zeichen" }, { name: "ou", label: "Ordner", type: "select", options: ous("Users (Standard)") }].concat(pwFields),
            check: v => !core.validSam(v.sam) ? "Der Anmeldename fehlt, ist zu lang oder enthält ein ungültiges Zeichen." : !(v.given + v.sn).trim() ? "Geben Sie einen Vor- oder Nachnamen ein." : pwCheck(v),
            run: async v => {
                await samba(["user", "create", v.sam, "--random-password"].concat(v.given.trim() ? ["--given-name=" + v.given.trim()] : [], v.sn.trim() ? ["--surname=" + v.sn.trim()] : [], v.ou ? ["--userou=" + v.ou] : []));
                // Lehnt die Kennwortrichtlinie ab, bleibt kein halbes Konto zurück
                try { await setPw(v.sam, v); } catch (ex) { await samba(["user", "delete", v.sam]).catch(() => {}); throw ex; }
            } }).then(done("Der Benutzer wurde angelegt."));
        const newGroup = () => ui.panel({ title: "Neue Gruppe", ok: "Erstellen", fields: [{ name: "sam", label: "Name" }, { name: "text", label: "Beschreibung" }, { name: "ou", label: "Ordner", type: "select", options: ous("Users (Standard)") },
                { name: "scope", label: "Bereich", type: "select", value: "Global", options: [["Domain", "Lokal (in Domäne)"], ["Global", "Global"], ["Universal", "Universal"]] }, { name: "kind", label: "Typ", type: "select", value: "Security", options: [["Security", "Sicherheit"], ["Distribution", "Verteiler"]] }],
            check: v => core.validSam(v.sam, true) ? "" : "Der Name fehlt oder enthält ein ungültiges Zeichen.",
            run: v => samba(["group", "add", v.sam, "--group-scope=" + v.scope, "--group-type=" + v.kind].concat(v.text.trim() ? ["--description=" + v.text.trim()] : [], v.ou ? ["--groupou=" + v.ou] : [])) }).then(done("Die Gruppe wurde angelegt."));
        // Mitglied und Gruppe: add/remove, für beide Seiten derselbe Befehl
        const member = (verb, g, sam) => samba(["group", verb, g, sam]);
        const join = r => {
            const isGroup = r.type === "Gruppe", have = isGroup ? r.members : r.memberOf;
            const pick = all.filter(x => x.account && x.dn !== r.dn && !have.includes(x.dn) && (isGroup || x.type === "Gruppe")).map(x => [x.account, x.type + ", " + x.name]);
            return ui.panel({ title: isGroup ? "Mitglied hinzufügen" : "Zu Gruppe hinzufügen", ok: "Hinzufügen", text: "\"" + r.name + "\"", fields: [{ name: "sam", label: isGroup ? "Benutzer, Computer oder Gruppe" : "Gruppe", list: pick, note: "Tippen Sie die ersten Buchstaben des Anmelde- oder Gruppennamens." }],
                check: v => pick.some(p => p[0].toLowerCase() === v.sam.trim().toLowerCase()) ? "" : "Diesen Namen gibt es nicht, oder er ist schon eingetragen.",
                run: v => isGroup ? member("addmembers", r.account, v.sam.trim()) : member("addmembers", v.sam.trim(), r.account) }).then(done("Die Mitgliedschaft wurde eingetragen."));
        };
        const names = (r, list, title, isGroup) => list.length > 0 && h("div", null, h("span", null, title), list.map(dn => {
            const o = all.find(x => x.dn === dn), n = o ? o.name : dn.replace(/^[A-Z]+=((?:[^,\\]|\\.)*).*/i, "$1");
            const drop = () => ui.confirm("Mitgliedschaft entfernen", "\"" + (isGroup ? n : r.name) + "\" ist danach nicht mehr Mitglied von \"" + (isGroup ? r.name : n) + "\".", "Entfernen", () => isGroup ? member("removemembers", r.account, o.account) : member("removemembers", o.account, r.account)).then(done("Die Mitgliedschaft wurde entfernt."));
            return h("div", null, n + " ", o && o.account && h("a", { role: "button", tabindex: "0", onclick: drop, onkeydown: ev => { if (ev.key === "Enter") drop(); } }, "entfernen"));
        }));
        const list = ui.list({ key: r => r.dn, multi: true, empty: "Dieser Server ist kein Domänencontroller, oder das Verzeichnis ist leer.",
            columns: [{ title: "Name", get: r => r.name }, { title: "Typ", get: r => r.type }, { title: "Status", get: r => r.enabled === null ? "" : r.enabled ? "Aktiviert" : "Deaktiviert", show: r => r.enabled === false ? h("span", { class: "st-warn" }, "Deaktiviert") : r.enabled ? "Aktiviert" : "" }, { title: "Anmeldename", get: r => r.account }, { title: "Ordner", get: r => r.folder }, { title: "Beschreibung", get: r => r.description }],
            commands: [{ icon: "add", label: "Neuer Benutzer", run: newUser, on: () => all.length > 0 }, { icon: "users", label: "Neue Gruppe", run: newGroup, on: () => all.length > 0 },
                { icon: "key", label: "Kennwort zurücksetzen", on: user, run: r => ui.panel({ title: "Kennwort zurücksetzen", text: "Neues Kennwort für \"" + r[0].name + "\"", fields: pwFields.concat([{ name: "unlock", label: "Kontosperrung aufheben", type: "check" }]), check: pwCheck,
                    run: v => setPw(r[0].account, v).then(() => v.unlock && samba(["user", "unlock", r[0].account])) }).then(done("Das Kennwort wurde geändert.")) },
                { icon: "copy", label: "Mitgliedschaft hinzufügen", on: r => one(r) && (r[0].enabled !== null || r[0].type === "Gruppe"), run: r => join(r[0]) },
                { icon: "start", label: "Aktivieren", on: r => accounts(r) && r.some(x => !x.enabled), run: enable(true) },
                { icon: "stop", label: "Deaktivieren", on: r => accounts(r) && r.some(x => x.enabled), run: r => ui.confirm("Konten deaktivieren", ["Die Benutzer oder Computer können sich danach nicht mehr anmelden:", h("ul", null, r.map(x => h("li", null, x.name)))], "Deaktivieren").then(ok => ok && enable(false)(r)) },
                { icon: "remove", label: "Löschen", on: r => r.length > 0 && r.every(x => !x.system && ["Benutzer", "Gruppe", "Computer"].includes(x.type)), run: r => ui.confirm("Löschen", ["Gelöschte Konten lassen sich nicht einfach wiederherstellen. Ein neues mit demselben Namen bekommt eine andere SID und damit keine der alten Rechte. Oft genügt Deaktivieren.", h("ul", null, r.map(x => h("li", null, x.type + ": " + x.name)))], "Löschen",
                    () => each(r, x => samba([{ Benutzer: "user", Gruppe: "group", Computer: "computer" }[x.type], "delete", x.type === "Computer" ? x.account.replace(/\$$/, "") : x.account]))).then(ok => ok && go()) },
                { icon: "refresh", label: "Aktualisieren", run: go }],
            detail: r => [h("h3", null, r.name), h("div", { class: "facts" }, [["Pfad", r.dn], ["E-Mail", r.mail]].filter(x => x[1]).map(x => h("div", null, h("span", null, x[0]), x[1])), names(r, r.memberOf, "Mitglied von", false), names(r, r.members, "Mitglieder", true))] });
        const reload = load(S, list, () => S.script("[ -f \"$1\" ] || exit 0; exec ldbsearch -H \"$1\" '(|(&(objectCategory=person)(objectClass=user))(objectClass=computer)(objectClass=group)(objectClass=contact)(objectClass=organizationalUnit))' objectClass name ou sAMAccountName description mail userAccountControl member memberOf isCriticalSystemObject 2>/dev/null", [SAM]).then(t => all = core.directory(t)));
        return [TITLE("Active Directory"), list.el];
    } });

    // Werkzeuge, die ein Programm von ice2k auf dem Server brauchen (Paket ice2k-cli)
    const cli = (S, name) => (args) => S.run([name].concat(args)).then(t => t, ex => { throw ex.problem === "not-found" ? new Error("Auf diesem Server fehlt das Programm " + name + ". Installieren Sie das Paket ice2k-cli.") : ex; })
        .catch(ex => { if (ex.exit_status !== 3) throw ex; ui.toast(ex.message, true); return ""; });     // gespeichert, aber nicht wirksam

    // ---- DHCP ------------------------------------------------------------------------
    tools.push({ id: "dhcp", title: "DHCP", icon: "network", open(S) {
        const run = cli(S, "ice2k-dhcp"), get = () => run(["show"]).then(JSON.parse);
        const note = h("p", { class: "note", hidden: true }, "Der Dienst kea-dhcp4-server läuft nicht. Clients bekommen zurzeit keine Adressen.");
        const read = pick => () => get().then(d => { note.hidden = d.running; return pick(d); });
        const nice = s => s.name ? s.name + " (" + s.subnet + ")" : s.subnet;
        const common = s => [{ name: "name", label: "Name", value: s && s.name }], opts = s => [{ name: "router", label: "Router (Standardgateway)", value: s && s.router }, { name: "dns", label: "DNS-Server", value: s && s.dns, note: "mehrere mit Komma getrennt" }, { name: "domain", label: "DNS-Domäne", value: s && s.domain }, { name: "hours", label: "Leasedauer in Stunden", value: String(s ? s.hours || 1 : 192), type: "number" }];
        const tail = v => [v.name.trim(), v.router.trim(), v.dns.trim(), v.domain.trim(), v.hours];
        const scopes = () => {
            const list = ui.list({ key: s => s.subnet, empty: "Keine Bereiche.", columns: [{ title: "Bereich", get: s => s.subnet }, { title: "Name", get: s => s.name }, { title: "Status", get: s => s.active ? "Aktiv" : "Deaktiviert", show: s => h("span", { class: s.active ? "st-good" : "st-warn" }, s.active ? "Aktiv" : "Deaktiviert") }, { title: "Adresspool", get: s => s.pools.join(", ") },
                    { title: "Belegt", cls: "num", get: s => s.used + " von " + s.total, sort: s => s.total ? s.used / s.total : 0 }, { title: "Router", get: s => s.router }, { title: "DNS-Server", get: s => s.dns }],
                commands: [{ icon: "add", label: "Neuer Bereich", run: () => ui.panel({ title: "Neuer Bereich", ok: "Erstellen", fields: common().concat([{ name: "net", label: "Netz", note: "zum Beispiel 192.168.1.0/24" }, { name: "from", label: "Erste Adresse" }, { name: "to", label: "Letzte Adresse" }], opts()), text: "In einem Netz darf nur ein DHCP-Server Adressen verteilen. Schalten Sie den des Routers vorher ab.",
                        run: v => run(["add-scope", v.net.trim(), v.from.trim(), v.to.trim()].concat(tail(v))) }).then(ok => ok && go()) },
                    { icon: "edit", label: "Eigenschaften", on: one, run: r => ui.panel({ title: nice(r[0]), fields: common(r[0]).concat(opts(r[0])), run: v => run(["set-scope", r[0].subnet].concat(tail(v))) }).then(ok => ok && go()) },
                    { icon: "lock", label: "Aktivieren/Deaktivieren", on: one, run: r => ui.confirm(r[0].active ? "Bereich deaktivieren" : "Bereich aktivieren", r[0].active ? "Clients in " + nice(r[0]) + " bekommen danach keine Adresse mehr und verlieren ihre beim Ablauf der Lease." : "Clients in " + nice(r[0]) + " bekommen danach wieder Adressen.", r[0].active ? "Deaktivieren" : "Aktivieren", () => run([r[0].active ? "deactivate" : "activate", r[0].subnet])).then(ok => ok && go()) },
                    { icon: "remove", label: "Löschen", on: one, run: r => ui.confirm("Bereich löschen", "\"" + nice(r[0]) + "\" wird mit " + r[0].reservations.length + " Reservierungen gelöscht.", "Löschen", () => run(["delete-scope", r[0].subnet])).then(ok => ok && go()) }, { icon: "refresh", label: "Aktualisieren", run: () => go() }] });
            const go = load(S, list, read(d => d.scopes));
            return list.el;
        };
        let known = [];
        const reserve = (l) => ui.panel({ title: "Neue Reservierung", ok: "Erstellen", fields: [{ name: "net", label: "Bereich", type: "select", value: l && l.subnet, options: known.map(s => [s.subnet, nice(s)]) }, { name: "ip", label: "IP-Adresse", value: l && l.ip }, { name: "mac", label: "MAC-Adresse", value: l && l.mac }, { name: "name", label: "Name", value: l && l.name }],
            run: v => run(["add-reservation", v.net, v.ip.trim(), v.mac.trim(), v.name.trim()]) });
        const leases = () => {
            const list = ui.list({ key: l => l.ip, empty: "Zurzeit hat kein Client eine Adresse.", columns: [{ title: "IP-Adresse", get: l => l.ip }, { title: "Name", get: l => l.name }, { title: "MAC-Adresse", get: l => l.mac }, { title: "Gültig bis", cls: "nowrap", get: l => when(l.expire * 1000), sort: l => l.expire }, { title: "Status", get: l => l.declined ? "Adresskonflikt" : "Aktiv", show: l => h("span", { class: l.declined ? "st-bad" : "" }, l.declined ? "Adresskonflikt" : "Aktiv") }],
                commands: [{ icon: "lock", label: "Reservieren", on: l => one(l) && known.some(s => s.id === l[0].subnetId), run: l => reserve(Object.assign({ subnet: known.find(s => s.id === l[0].subnetId).subnet }, l[0])).then(ok => { if (ok) { ui.toast("Die Adresse ist reserviert."); go(); } }) }, { icon: "refresh", label: "Aktualisieren", run: () => go() }] });
            const go = load(S, list, read(d => { known = d.scopes; return d.leases; }));
            return list.el;
        };
        const reservations = () => {
            const list = ui.list({ key: r => r.subnet + r.ip, empty: "Keine Reservierungen.", columns: [{ title: "IP-Adresse", get: r => r.ip }, { title: "Name", get: r => r.name }, { title: "MAC-Adresse", get: r => r.mac }, { title: "Bereich", get: r => r.subnet }],
                commands: [{ icon: "add", label: "Neue Reservierung", on: () => known.length > 0, run: () => reserve().then(ok => ok && go()) }, { icon: "remove", label: "Löschen", on: one, run: r => ui.confirm("Reservierung löschen", "\"" + (r[0].name || r[0].mac) + "\" bekommt danach eine beliebige freie Adresse statt " + r[0].ip + ".", "Löschen", () => run(["delete-reservation", r[0].subnet, r[0].ip])).then(ok => ok && go()) }, { icon: "refresh", label: "Aktualisieren", run: () => go() }] });
            const go = load(S, list, read(d => { known = d.scopes; return d.scopes.flatMap(s => s.reservations.map(r => Object.assign({ subnet: s.subnet }, r))); }));
            return list.el;
        };
        return [TITLE("DHCP"), note, ui.tabs([["Bereiche", scopes], ["Adressleases", leases], ["Reservierungen", reservations]])];
    } });

    // ---- DNS --------------------------------------------------------------------------
    tools.push({ id: "dns", title: "DNS", icon: "server", open(S) {
        const run = cli(S, "ice2k-dns"), crumbs = h("nav", { class: "crumbs", "aria-label": "Zone" }), page = h("div");
        page.style.display = "contents";
        let dc = false;
        const TYPES = [["A", "Host (A)"], ["AAAA", "Host (AAAA, IPv6)"], ["CNAME", "Alias (CNAME)"], ["MX", "Mailserver (MX)"], ["TXT", "Text (TXT)"], ["SRV", "Dienst (SRV)"], ["PTR", "Zeiger (PTR)"], ["NS", "Namenserver (NS)"]], editable = r => TYPES.some(t => t[0] === r.rawType);
        const HINT = "A: 192.168.1.10. MX: 10 mail.firma.example. SRV: Priorität Gewichtung Port Ziel. Ein Ziel mit Punkt gilt als vollständiger Name.";
        const zones = () => {
            ui.fill(crumbs, h("button", { onclick: zones }, "Zonen"));
            const list = ui.list({ key: z => z.name, open: z => records(z, ""), empty: "Keine Zonen.", columns: [{ title: "Name", get: z => z.name, show: z => h("a", { onclick: ev => { ev.stopPropagation(); records(z, ""); } }, z.name) }, { title: "Typ", get: z => z.type }, { title: "Richtung", get: z => z.reverse ? "Reverse-Lookupzone" : "Forward-Lookupzone" }, { title: "Master", get: z => z.masters.join(", ") }],
                commands: [{ icon: "add", label: "Neue Zone", run: () => ui.panel({ title: "Neue primäre Zone", ok: "Erstellen", fields: [{ name: "name", label: "Zonenname", note: "zum Beispiel firma.example oder 1.168.192.in-addr.arpa" }].concat(dc ? [{ name: "kind", label: "Speichern", type: "select", value: "ad", options: [["ad", "In Active Directory"], ["file", "In einer Datei auf diesem Server"]] }] : []),
                        run: v => run(["create-zone", v.name.trim().toLowerCase(), v.kind || "file"]) }).then(ok => ok && go()) },
                    { icon: "remove", label: "Löschen", on: z => one(z) && !z[0].name.startsWith("_msdcs."), run: z => ui.confirm("Zone löschen", ["Alle Einträge in \"" + z[0].name + "\" gehen verloren." + (z[0].ad ? " Die Zone verschwindet auf allen Domänencontrollern. Ist es die Zone der Domäne selbst, kann sich niemand mehr anmelden." : "")], "Löschen", () => run(["delete-zone", z[0].name])).then(ok => ok && go()) },
                    { icon: "restart", label: "Cache leeren", run: () => S.busy(run(["flush"])).then(() => ui.toast("Der DNS-Cache ist leer."), ui.fail) }, { icon: "refresh", label: "Aktualisieren", run: () => go() }] });
            ui.fill(page, list.el);
            const go = load(S, list, () => run(["zones"]).then(t => { const d = JSON.parse(t); dc = d.dc; if (d.warning) ui.toast(d.warning, true); return d.zones; }));
        };
        const records = (z, path) => {
            const parts = path ? path.split(".") : [];
            ui.fill(crumbs, h("button", { onclick: zones }, "Zonen"), "›", h("button", { onclick: () => records(z, "") }, z.name), parts.map((p, i) => { const sub = parts.slice(parts.length - 1 - i).join("."); return ["›", h("button", { onclick: () => records(z, sub) }, parts[parts.length - 1 - i])]; }));
            const down = r => r.name + (path ? "." + path : "");
            const form = r => [{ name: "name", label: "Name", value: r ? (r.rawName === "@" ? "" : r.rawName) : "", note: r ? "bezogen auf die Zone " + z.name : "leer für " + (path ? path + "." : "") + z.name + " selbst" }, { name: "type", label: "Typ", type: "select", value: r ? r.rawType : "A", options: r ? TYPES.filter(t => t[0] === r.rawType) : TYPES }, { name: "data", label: "Daten", value: r ? r.rawData : "", note: HINT }];
            const check = v => core.dnsLine(v.name, v.type, v.data).error || "";
            const list = ui.list({ key: r => r.rawName + " " + r.rawType + " " + r.rawData + (r.folder ? "/" : ""), open: r => r.folder && records(z, down(r)), empty: "Keine Einträge.",
                columns: [{ title: "Name", get: r => r.name, sort: r => (r.folder ? "0" : "1") + r.name, show: r => r.folder ? h("a", { onclick: ev => { ev.stopPropagation(); records(z, down(r)); } }, r.name + "/") : r.name }, { title: "Typ", get: r => r.folder ? "Domäne" : r.type }, { title: "Daten", get: r => r.data }],
                commands: z.editable ? [{ icon: "add", label: "Neuer Eintrag", run: () => ui.panel({ title: "Neuer Eintrag", ok: "Erstellen", fields: form(), check, run: v => run(["add", z.name, path, core.dnsLine(v.name, v.type, v.data).line]) }).then(ok => ok && go()) },
                    { icon: "edit", label: "Bearbeiten", on: r => one(r) && !r[0].folder && editable(r[0]), run: r => ui.panel({ title: "Eintrag bearbeiten", fields: form(r[0]), check, run: v => run(["modify", z.name, r[0].rawName, r[0].rawType, r[0].rawData, core.dnsLine(v.name, v.type, v.data).line]) }).then(ok => ok && go()) },
                    { icon: "remove", label: "Löschen", on: r => one(r) && !r[0].folder && r[0].rawType !== "SOA", run: r => ui.confirm("Eintrag löschen", "Möchten Sie den Eintrag \"" + r[0].name + "\" (" + r[0].type + ", " + r[0].data + ") löschen?", "Löschen", () => run(["delete", z.name, r[0].rawName, r[0].rawType, r[0].rawData])).then(ok => ok && go()) }, { icon: "refresh", label: "Aktualisieren", run: () => go() }]
                    : [{ icon: "refresh", label: "Aktualisieren", run: () => go() }] });
            ui.fill(page, list.el);
            const go = load(S, list, () => run(["records", z.name].concat(path ? [path] : [])).then(JSON.parse));
        };
        zones();
        return [TITLE("DNS"), crumbs, page];
    } });

    // ---- Dateien ---------------------------------------------------------------------
    tools.push({ id: "files", title: "Dateien und Dateifreigabe", icon: "files", open(S) {
        const browse = () => {
            const crumbs = h("nav", { class: "crumbs", "aria-label": "Pfad" }), MAX = 64 * 1024 * 1024;
            let dir = S.state.dir || "/";
            const goto = d => {
                S.busy(S.bytes("cd -- \"$1\" && find . -mindepth 1 -maxdepth 1 -printf '%y\\t%s\\t%T@\\t%M\\t%u\\t%g\\t%f\\0'", [d])).then(t => {
                    if (!S.alive()) return;
                    dir = S.state.dir = d;
                    const p = d.split("/").filter(Boolean);
                    ui.fill(crumbs, h("button", { onclick: () => goto("/") }, S.label), p.map((x, i) => ["›", h("button", { onclick: () => goto("/" + p.slice(0, i + 1).join("/")) }, x)]));
                    list.clear(); list.set(core.files(t));
                }, ui.fail);
            };
            const open = r => { if (r.type === "d") goto(core.path(dir, r.name)); else if (r.type === "l") S.script("[ -d \"$1\" ] && echo d; true", [core.path(dir, r.name)]).then(t => t.trim() === "d" ? goto(core.path(dir, r.name)) : ui.toast("Diese Verknüpfung zeigt auf eine Datei.")); else download(r); };
            const download = r => {
                if (r.size > MAX) { ui.toast("Dateien über " + core.size(MAX) + " lassen sich hier nicht herunterladen. Nehmen Sie dafür eine Freigabe oder scp.", true); return; }
                S.busy(cockpit.file(core.path(dir, r.name), S.opts({ binary: true, max_read_size: MAX })).read()).then(data => {
                    const a = h("a", { href: URL.createObjectURL(new Blob([data])), download: r.name });
                    document.body.append(a); a.click(); a.remove(); setTimeout(() => URL.revokeObjectURL(a.href), 60000);
                }, ui.fail);
            };
            const pick = h("input", { type: "file", multiple: true, hidden: true, onchange: async () => {
                for (const f of pick.files) {
                    if (f.size > MAX) { ui.toast(f.name + " ist größer als " + core.size(MAX) + ".", true); continue; }
                    const target = core.path(dir, f.name);
                    const exists = (await S.script("[ -e \"$1\" ] && echo ja; true", [target])).trim() === "ja";
                    if (exists && !await ui.confirm("Datei ersetzen", "\"" + f.name + "\" gibt es in diesem Ordner schon. Möchten Sie die vorhandene Datei ersetzen?", "Ersetzen")) continue;
                    try { await S.busy(f.arrayBuffer().then(b => cockpit.file(target, S.opts({ binary: true })).replace(new Uint8Array(b)))); ui.toast(f.name + " wurde hochgeladen."); } catch (ex) { ui.fail(ex); }
                }
                pick.value = ""; goto(dir);
            } });
            const nameField = (label, value) => [{ name: "name", label, value }], check = v => core.validFileName(v.name) ? "" : "Der Name ist leer oder enthält einen Schrägstrich.";
            const list = ui.list({ key: r => r.name, multi: true, empty: "Dieser Ordner ist leer.", open,
                columns: [{ title: "Name", get: r => r.name, sort: r => (r.type === "d" ? "0" : "1") + r.name, show: r => h("a", { onclick: ev => { ev.stopPropagation(); open(r); } }, r.name + (r.type === "d" ? "/" : "")) }, { title: "Änderungsdatum", cls: "nowrap", get: r => when(r.time), sort: r => r.time }, { title: "Typ", get: r => ({ d: "Dateiordner", f: "Datei", l: "Verknüpfung" })[r.type] || "Gerät" },
                    { title: "Größe", cls: "num", get: r => r.type === "f" ? core.size(r.size) : "", sort: r => r.type === "f" ? r.size : -1 }, { title: "Besitzer", get: r => r.owner + ":" + r.group }, { title: "Rechte", get: r => r.mode }],
                commands: [{ icon: "up", label: "Nach oben", run: () => goto(core.path(dir, "..")) },
                    { icon: "add", label: "Neuer Ordner", run: () => ui.panel({ title: "Neuer Ordner", fields: nameField("Name des Ordners"), check, ok: "Erstellen", run: v => S.run(["mkdir", "--", core.path(dir, v.name)]) }).then(ok => ok && goto(dir)) },
                    { icon: "upload", label: "Hochladen", run: () => pick.click() }, { icon: "down", label: "Herunterladen", on: r => one(r) && r[0].type === "f", run: r => download(r[0]) },
                    { icon: "edit", label: "Umbenennen", on: one, run: r => ui.panel({ title: "Umbenennen", fields: nameField("Neuer Name", r[0].name), check, run: v => S.script("[ ! -e \"$2\" ] || { echo 'Diesen Namen gibt es in dem Ordner schon.' >&2; exit 1; }; mv -T -- \"$1\" \"$2\"", [core.path(dir, r[0].name), core.path(dir, v.name)]) }).then(ok => ok && goto(dir)) },
                    { icon: "remove", label: "Löschen", on: some, run: r => ui.confirm("Löschen", ["Einen Papierkorb gibt es hier nicht. Folgendes wird endgültig gelöscht, Ordner mit allem Inhalt:", h("ul", null, r.map(x => h("li", null, core.path(dir, x.name))))], "Löschen", () => S.run(["rm", "-r", "--one-file-system", "--"].concat(r.map(x => core.path(dir, x.name))))).then(ok => ok && goto(dir)) },
                    { icon: "refresh", label: "Aktualisieren", run: () => goto(dir) }] });
            goto(dir);
            return [crumbs, list.el, pick];
        };
        const shares = () => {
            const CONF = "/etc/samba/smb.conf", system = r => /^(sysvol|netlogon)$/i.test(r.name);
            let all = [];
            // Erst prüfen, dann ersetzen: Mit einer kaputten smb.conf startet Samba nicht mehr
            const write = async (old, now) => {
                const text = core.editShare(await S.run(["cat", CONF]), old, now);
                if (text === null) throw new Error("\"" + old + "\" steht nicht in " + CONF + ".");
                await S.script("t=$(mktemp \"$1.XXXXXX\") || exit 1; cat > \"$t\"; if ! e=$(testparm -s \"$t\" 2>&1 >/dev/null); then rm -f \"$t\"; echo \"$e\" >&2; exit 1; fi; cp -p \"$1\" \"$1.ice2k-alt\" && cat \"$t\" > \"$1\"; r=$?; rm -f \"$t\"; [ $r = 0 ] && smbcontrol all reload-config >/dev/null 2>&1; exit $r", [CONF], text);
            };
            const form = r => ui.panel({ title: r ? "Freigabe " + r.name : "Neue Freigabe", ok: r ? "OK" : "Erstellen", text: "Wer auf die Dateien zugreifen darf, bestimmen zusätzlich die Rechte des Ordners.",
                fields: [{ name: "name", label: "Freigabename", value: r && r.name }, { name: "path", label: "Ordner", value: r && r.path }, { name: "comment", label: "Beschreibung", value: r && r.comment }, { name: "readonly", label: "Schreibgeschützt", type: "check", value: r && r.readonly }, { name: "make", label: "Ordner anlegen, falls er fehlt", type: "check" }],
                check: v => core.shareProblem(v, all.filter(x => x !== r).map(x => x.name)),
                run: async v => {
                    await S.script(v.make ? "mkdir -p -- \"$1\"" : "[ -d \"$1\" ] || { echo \"Den Ordner $1 gibt es nicht.\" >&2; exit 1; }", [v.path.trim()]);
                    await write(r ? r.name : "", { name: v.name.trim(), path: v.path.trim(), comment: v.comment.trim(), readonly: v.readonly });
                } }).then(ok => ok && go());
            const list = ui.list({ key: r => r.name, empty: "Keine Dateifreigaben.", columns: [{ title: "Name", get: r => r.name }, { title: "Pfad", get: r => r.path, show: r => h("a", { onclick: () => { S.state.dir = r.path; S.reload(); } }, r.path) }, { title: "Zugriff", get: r => r.readonly ? "Schreibgeschützt" : "Lesen und Schreiben" }, { title: "Beschreibung", get: r => r.comment }],
                commands: [{ icon: "add", label: "Neue Freigabe", run: () => form() }, { icon: "edit", label: "Eigenschaften", on: r => one(r) && !system(r[0]), run: r => form(r[0]) },
                    { icon: "remove", label: "Freigabe beenden", on: r => one(r) && !system(r[0]), run: r => ui.confirm("Freigabe beenden", "\"" + r[0].name + "\" ist danach im Netz nicht mehr erreichbar. Der Ordner " + r[0].path + " und seine Dateien bleiben erhalten.", "Beenden", () => write(r[0].name, null)).then(ok => ok && go()) },
                    { icon: "refresh", label: "Aktualisieren", run: () => go() }] });
            const go = load(S, list, () => S.script("command -v testparm >/dev/null || exit 0; testparm -s 2>/dev/null").then(t => all = core.shares(t)));
            return list.el;
        };
        return [TITLE("Dateien und Dateifreigabe"), ui.tabs([["Dateien", browse], ["Dateifreigaben", shares], ["SMB3 / Datei-HA", () => window.haViews.smb(S)], ["Speichermigration", () => window.haViews.migration(S)]])];
    } });

    // ---- Lokale Benutzer und Gruppen -------------------------------------------------------
    tools.push({ id: "users", title: "Lokale Benutzer und Gruppen", icon: "users", open(S) {
        const read = () => S.script("echo @@passwd; cat /etc/passwd; echo @@group; cat /etc/group; echo @@shadow; cat /etc/shadow 2>/dev/null; true").then(t => { const s = core.sections(t); return core.accounts(s.passwd, s.group, s.shadow); });
        const pwCheck = v => v.pw.length < 8 ? "Das Kennwort braucht mindestens 8 Zeichen." : /[\n:]/.test(v.pw) ? "Das Kennwort enthält ein Zeichen, das hier nicht geht." : v.pw !== v.pw2 ? "Die Kennwörter stimmen nicht überein." : "";
        const pwFields = [{ name: "pw", label: "Kennwort", type: "password" }, { name: "pw2", label: "Kennwort bestätigen", type: "password" }];
        // Linux- und Samba-Konto mit demselben Kennwort, wie in der
        // Computerverwaltung; auf einem Domänencontroller nur das Linux-Konto.
        const setPw = (user, pw) => S.script("IFS= read -r p; printf '%s:%s\\n' \"$1\" \"$p\" | chpasswd || exit 1; if command -v pdbedit >/dev/null && ! testparm -s --parameter-name='server role' 2>/dev/null | grep -qi 'domain controller'; then printf '%s\\n%s\\n' \"$p\" \"$p\" | smbpasswd -s -a \"$1\" >/dev/null || exit 1; fi", [user], pw + "\n");
        const users = () => {
            const list = ui.list({ key: r => r.name, columns: [{ title: "Name", get: r => r.name }, { title: "Vollständiger Name", get: r => r.fullName }, { title: "Status", get: r => r.state === "locked" ? "Deaktiviert" : r.state === "none" ? "Kein Kennwort gesetzt" : "Aktiviert" }, { title: "Gruppen", get: r => r.groups.join(", ") }, { title: "Basisordner", get: r => r.home }],
                commands: [{ icon: "add", label: "Neuer Benutzer", run: () => ui.panel({ title: "Neuer Benutzer", ok: "Erstellen", fields: [{ name: "name", label: "Name", note: "Kleinbuchstaben, Ziffern, Binde- und Unterstrich" }, { name: "full", label: "Vollständiger Name" }].concat(pwFields),
                        check: v => !core.validAccount(v.name) ? "Der Name beginnt mit einem Kleinbuchstaben und enthält nur Kleinbuchstaben, Ziffern, Binde- und Unterstrich." : /[:,\n]/.test(v.full) ? "Der vollständige Name darf kein Komma und keinen Doppelpunkt enthalten." : pwCheck(v),
                        run: v => S.run(["useradd", "-m", "-s", "/bin/bash", "-c", v.full, "--", v.name]).then(() => setPw(v.name, v.pw)) }).then(ok => ok && go()) },
                    { icon: "key", label: "Kennwort festlegen", on: one, run: r => ui.panel({ title: "Kennwort für " + r[0].name, fields: pwFields, check: pwCheck, run: v => setPw(r[0].name, v.pw) }).then(ok => { if (ok) { ui.toast("Das Kennwort wurde geändert."); go(); } }) },
                    { icon: "lock", label: "Aktivieren/Deaktivieren", on: r => one(r) && r[0].uid !== 0 && r[0].state !== "none", run: r => { const off = r[0].state !== "locked"; ui.confirm(off ? "Konto deaktivieren" : "Konto aktivieren", off ? "\"" + r[0].name + "\" kann sich danach nicht mehr mit Kennwort anmelden. Eine Anmeldung mit SSH-Schlüssel wird ebenfalls gesperrt." : "\"" + r[0].name + "\" kann sich danach wieder anmelden.", off ? "Deaktivieren" : "Aktivieren", () => S.run(off ? ["usermod", "-L", "-e", "1", "--", r[0].name] : ["usermod", "-U", "-e", "", "--", r[0].name])).then(ok => ok && go()); } },
                    { icon: "users", label: "Gruppen verwalten", on: one, run: r => read().then(a => { const own = r[0].groups[0]; const gs = a.groups.filter(g => g.name !== own); return ui.panel({ title: "Gruppen von " + r[0].name, fields: gs.map(g => ({ name: g.name, label: g.name, type: "check", value: g.members.includes(r[0].name) })), run: async v => { for (const g of gs) { const was = g.members.includes(r[0].name); if (v[g.name] !== was) await S.run(["gpasswd", was ? "-d" : "-a", r[0].name, g.name]); } } }); }).then(ok => ok && go(), ui.fail) },
                    { icon: "remove", label: "Löschen", on: r => one(r) && r[0].uid !== 0, run: r => ui.panel({ title: "Benutzer löschen", danger: true, ok: "Löschen", text: "Möchten Sie \"" + r[0].name + "\" löschen? Ein neues Konto mit demselben Namen bekommt andere Rechte.", fields: [{ name: "home", label: "Basisordner " + r[0].home + " ebenfalls löschen", type: "check" }], run: v => S.run(["userdel"].concat(v.home ? ["-r"] : [], ["--", r[0].name])) }).then(ok => ok && go()) },
                    { icon: "refresh", label: "Aktualisieren", run: () => go() }] });
            const go = load(S, list, () => read().then(a => a.users));
            return list.el;
        };
        const groups = () => {
            const list = ui.list({ key: r => r.name, columns: [{ title: "Name", get: r => r.name }, { title: "GID", cls: "num", get: r => r.gid }, { title: "Mitglieder", get: r => r.members.join(", ") }],
                commands: [{ icon: "add", label: "Neue Gruppe", run: () => ui.panel({ title: "Neue Gruppe", ok: "Erstellen", fields: [{ name: "name", label: "Name" }], check: v => core.validAccount(v.name) ? "" : "Der Name darf nur Kleinbuchstaben, Ziffern, Binde- und Unterstrich enthalten.", run: v => S.run(["groupadd", "--", v.name]) }).then(ok => ok && go()) },
                    { icon: "remove", label: "Löschen", on: r => one(r) && r[0].gid >= 1000, run: r => ui.confirm("Gruppe löschen", "Möchten Sie die Gruppe \"" + r[0].name + "\" löschen?", "Löschen", () => S.run(["groupdel", "--", r[0].name])).then(ok => ok && go()) }, { icon: "refresh", label: "Aktualisieren", run: () => go() }] });
            const go = load(S, list, () => read().then(a => a.groups));
            return list.el;
        };
        return [TITLE("Lokale Benutzer und Gruppen"), ui.tabs([["Benutzer", users], ["Gruppen", groups], ["Zeitlich begrenzte Rechte", () => haViews.jit(S)], ["Meine Admin-Aufgaben", () => haViews.jitMine(S)]])];
    } });

    // ---- Dienste -------------------------------------------------------------------------------
    tools.push({ id: "services", title: "Dienste", icon: "services", open(S) {
        const act = (verb, done) => r => S.busy(S.run(["systemctl", verb, "--", r[0].unit])).then(() => { ui.toast(r[0].name + " " + done); go(); }, ex => { ui.fail(ex); go(); });
        const list = ui.list({ key: r => r.unit, columns: [{ title: "Name", get: r => r.name }, { title: "Beschreibung", get: r => r.description }, { title: "Status", get: r => r.status, show: r => h("span", { class: r.active === "failed" ? "st-bad" : r.active === "active" ? "st-good" : "" }, r.sub === "exited" && r.active === "active" ? "Ausgeführt" : r.status) }, { title: "Starttyp", get: r => r.start }],
            commands: [{ icon: "start", label: "Starten", on: r => one(r) && r[0].active !== "active", run: act("start", "wurde gestartet.") }, { icon: "stop", label: "Beenden", on: r => one(r) && r[0].active === "active", run: r => ui.confirm("Dienst beenden", "Möchten Sie \"" + r[0].name + "\" beenden?" + (/^(ssh|cockpit|network|systemd-networkd|NetworkManager)/.test(r[0].name) ? " Ohne diesen Dienst verlieren Sie wahrscheinlich die Verbindung zum Server." : ""), "Beenden").then(ok => ok && act("stop", "wurde beendet.")(r)) },
                { icon: "restart", label: "Neu starten", on: r => one(r) && r[0].active === "active", run: act("restart", "wurde neu gestartet.") },
                { icon: "edit", label: "Einstellungen", on: r => one(r) && ["enabled", "disabled", "masked"].includes(r[0].state), run: r => ui.panel({ title: r[0].name, text: r[0].description, fields: [{ name: "start", label: "Starttyp", type: "select", value: r[0].state, options: [["enabled", "Automatisch"], ["disabled", "Manuell"], ["masked", "Deaktiviert"]] }],
                    run: async v => { if (v.start === r[0].state) return; if (r[0].state === "masked") await S.run(["systemctl", "unmask", "--", r[0].unit]); await S.run(["systemctl", { enabled: "enable", disabled: "disable", masked: "mask" }[v.start], "--", r[0].unit]); } }).then(ok => ok && go()) },
                { icon: "refresh", label: "Aktualisieren", run: () => go() }],
            detail: r => { const p = h("pre", null, "Wird geladen ..."); S.script("systemctl status --no-pager -n 15 -- \"$1\" 2>&1; true", [r.unit]).then(t => { p.textContent = t; }, ex => { p.textContent = ui.message(ex); }); return [h("h3", null, r.name), p]; } });
        const go = load(S, list, () => S.script("echo @@units; systemctl list-units --type=service --all --output=json; echo; echo @@files; systemctl list-unit-files --type=service --output=json").then(t => { const s = core.sections(t); return core.services(JSON.parse(s.units), JSON.parse(s.files)); }));
        return [TITLE("Dienste"), list.el];
    } });

    // ---- Ereignisse -----------------------------------------------------------------------------------
    tools.push({ id: "events", title: "Ereignisse", icon: "events", open(S) {
        const sel = (label, options, value) => h("select", { class: "field", "aria-label": label, onchange: () => go() }, options.map(o => h("option", { value: o[0], selected: o[0] === value }, o[1])));
        const level = sel("Ebene", [["7", "Alle Ebenen"], ["4", "Ab Warnung"], ["3", "Ab Fehler"], ["2", "Kritisch"]], S.state.level || "7"), since = sel("Zeitraum", [["-1h", "Letzte Stunde"], ["-24h", "Letzte 24 Stunden"], ["-7d", "Letzte 7 Tage"], ["-30d", "Letzte 30 Tage"]], S.state.since || "-24h");
        const list = ui.list({ key: r => String(r.cursor), sort: 1, desc: true, empty: "Keine Ereignisse in diesem Zeitraum.", extra: [level, since],
            columns: [{ title: "Ebene", get: r => r.level, show: r => h("span", { class: /Fehler|Kritisch/.test(r.level) ? "st-bad" : r.level === "Warnung" ? "st-warn" : "" }, r.level) }, { title: "Datum und Uhrzeit", cls: "nowrap", get: r => when(r.time), sort: r => r.time, descFirst: true }, { title: "Quelle", get: r => r.source }, { title: "Meldung", get: r => r.message, show: r => r.message.length > 200 ? r.message.slice(0, 200) + " ..." : r.message }],
            commands: [{ icon: "down", label: "Exportieren", run: () => { const q = s => "\"" + String(s).replace(/"/g, "\"\"").replace(/^([=+\-@])/, "'$1") + "\""; const csv = "\ufeff" + [["Ebene", "Datum", "Quelle", "Einheit", "Meldung"].join(";")].concat(all.map(r => [r.level, when(r.time), r.source, r.unit, r.message].map(q).join(";"))).join("\r\n"); const a = h("a", { href: URL.createObjectURL(new Blob([csv], { type: "text/csv" })), download: "ereignisse-" + S.label + ".csv" }); document.body.append(a); a.click(); a.remove(); } }, { icon: "refresh", label: "Aktualisieren", run: () => go() }],
            detail: r => [h("div", { class: "facts" }, [["Quelle", r.source], ["Dienst", r.unit], ["Prozess-ID", r.pid], ["Benutzer-ID", r.user], ["Datum und Uhrzeit", when(r.time)]].filter(x => x[1]).map(x => h("div", null, h("span", null, x[0]), x[1]))), h("pre", null, r.message)] });
        let all = [];
        const go = load(S, list, () => { S.state.level = level.value; S.state.since = since.value; return S.run(["journalctl", "--no-pager", "-o", "json", "-n", "2000", "-p", level.value, "--since", since.value]).then(t => all = core.events(t)); });
        return [TITLE("Ereignisse"), list.el];
    } });

    // ---- Geplante Aufgaben --------------------------------------------------------------------------------
    tools.push({ id: "tasks", title: "Geplante Aufgaben", icon: "tasks", open(S) {
        const us = v => Number(v) > 0 && Number(v) < 1e19 ? Number(v) / 1000 : 0;
        const list = ui.list({ key: r => r.unit, empty: "Keine geplanten Aufgaben.", columns: [{ title: "Name", get: r => r.unit.replace(/\.timer$/, "") }, { title: "Startet", get: r => r.activates || "" }, { title: "Nächste Ausführung", cls: "nowrap", get: r => us(r.next) ? when(us(r.next)) : "–", sort: r => us(r.next) }, { title: "Letzte Ausführung", cls: "nowrap", get: r => us(r.last) ? when(us(r.last)) : "–", sort: r => us(r.last) }],
            commands: [{ icon: "start", label: "Jetzt ausführen", on: r => one(r) && r[0].activates, run: r => S.busy(S.run(["systemctl", "start", "--no-block", "--", r[0].activates])).then(() => { ui.toast(r[0].activates + " wurde gestartet."); go(); }, ui.fail) }, { icon: "stop", label: "Deaktivieren", on: one, run: r => ui.confirm("Aufgabe deaktivieren", "\"" + r[0].unit + "\" läuft danach nicht mehr nach Plan, auch nicht nach einem Neustart.", "Deaktivieren", () => S.run(["systemctl", "disable", "--now", "--", r[0].unit])).then(ok => ok && go()) }, { icon: "refresh", label: "Aktualisieren", run: () => go() }] });
        const go = load(S, list, () => S.run(["systemctl", "list-timers", "--all", "--output=json"]).then(t => JSON.parse(t)));
        return [TITLE("Geplante Aufgaben"), list.el];
    } });

    // ---- Installierte Apps ----------------------------------------------------------------------------------
    tools.push({ id: "apps", title: "Installierte Apps", icon: "apps", open(S) {
        const job = h("div");
        const list = ui.list({ key: r => r.name, columns: [{ title: "Name", get: r => r.name }, { title: "Version", get: r => r.version }, { title: "Größe", cls: "num", get: r => core.size(r.size), sort: r => r.size, descFirst: true }, { title: "Beschreibung", get: r => r.text }],
            commands: [{ icon: "remove", label: "Entfernen", on: one, run: r => S.busy(S.run(["apt-get", "-s", "remove", "--", r[0].name])).then(t => { const gone = core.removals(t); return ui.confirm("App entfernen", [gone.length > 1 ? "Andere Pakete hängen davon ab. Insgesamt werden entfernt:" : "Folgendes wird entfernt. Einstellungen in /etc bleiben erhalten:", h("ul", null, gone.map(g => h("li", null, g)))], "Entfernen"); }).then(async ok => { if (ok) ui.fill(job, await packageJob(S, r[0].name + " entfernen", ["apt-get", "-y", "remove", "--", r[0].name])); }).catch(ui.fail) }, { icon: "refresh", label: "Aktualisieren", run: () => go() }] });
        const go = load(S, list, () => S.run(["dpkg-query", "-W", "-f", "${db:Status-Abbrev}\\t${binary:Package}\\t${Version}\\t${Installed-Size}\\t${binary:Summary}\\n"]).then(t => t.split("\n").map(l => l.split("\t")).filter(v => v[0] === "ii " || v[0] === "ii").map(v => ({ name: v[1], version: v[2], size: Number(v[3]) * 1024, text: v[4] || "" }))));
        return [TITLE("Installierte Apps"), list.el, job];
    } });

    // ---- Netzwerke -----------------------------------------------------------------------------------------------
    tools.push({ id: "network", title: "Netzwerke", icon: "network", open(S) {
        const list = ui.list({ key: r => r.name, columns: [{ title: "Name", get: r => r.name }, { title: "Status", get: r => r.up ? "Verbunden" : "Getrennt", show: r => h("span", { class: r.up ? "st-good" : "" }, r.up ? "Verbunden" : "Getrennt") }, { title: "IPv4", get: r => r.v4.join(", ") }, { title: "IPv6", get: r => r.v6.join(", ") }, { title: "Gateway", get: r => r.gateway }, { title: "MAC-Adresse", get: r => r.mac }], commands: [{ icon: "refresh", label: "Aktualisieren", run: () => go() }] });
        const go = load(S, list, () => S.script("echo @@a; ip -j addr; echo; echo @@r; ip -j route").then(t => { const s = core.sections(t); return core.networks(JSON.parse(s.a || "[]"), JSON.parse(s.r || "[]")); }));
        return [TITLE("Netzwerke"), list.el];
    } });

    // ---- Prozesse ---------------------------------------------------------------------------------------------------
    tools.push({ id: "processes", title: "Prozesse", icon: "processes", open(S) {
        const list = ui.list({ key: r => String(r.pid), sort: 3, desc: true, columns: [{ title: "Name", get: r => r.name }, { title: "PID", cls: "num", get: r => r.pid }, { title: "Benutzer", get: r => r.user }, { title: "CPU", cls: "num", get: r => r.cpu.toLocaleString("de-DE", { minimumFractionDigits: 1 }) + " %", sort: r => r.cpu, descFirst: true }, { title: "Arbeitsspeicher", cls: "num", get: r => core.size(r.memory), sort: r => r.memory, descFirst: true }, { title: "Threads", cls: "num", get: r => r.threads }],
            commands: [{ icon: "stop", label: "Task beenden", on: r => one(r) && r[0].pid > 1, run: r => ui.panel({ title: "Task beenden", danger: true, ok: "Beenden", text: "Möchten Sie \"" + r[0].name + "\" (PID " + r[0].pid + ") beenden? Nicht gespeicherte Daten gehen verloren.", fields: [{ name: "hard", label: "Sofort erzwingen, ohne dass das Programm aufräumen kann", type: "check" }], run: v => S.run(["kill", v.hard ? "-KILL" : "-TERM", String(r[0].pid)]) }).then(ok => ok && setTimeout(go, 700)) }, { icon: "refresh", label: "Aktualisieren", run: () => go() }],
            detail: r => [h("h3", null, r.name), h("p", null, "Läuft seit " + core.duration(r.age) + " (T:hh:mm:ss)"), h("pre", null, r.command)] });
        const get = () => S.run(["ps", "-eo", "pid=,user:32=,pcpu=,rss=,nlwp=,etimes=,comm:64=,args="]).then(core.processes), go = load(S, list, get);
        S.every(5000, () => get().then(r => S.alive() && list.set(r)));
        return [TITLE("Prozesse"), list.el];
    } });

    // ---- Speicher --------------------------------------------------------------------------------------------------------
    tools.push({ id: "storage", title: "Speicher", icon: "storage", open(S) {
        const get = () => S.run(["lsblk", "-J", "-b", "-o", "NAME,PATH,SIZE,TYPE,FSTYPE,LABEL,MOUNTPOINTS,MODEL,ROTA,FSAVAIL,FSSIZE"]).then(t => core.volumes(JSON.parse(t)));
        const volumes = () => {
            const list = ui.list({ key: r => r.name, empty: "Keine Volumes.", columns: [{ title: "Volume", get: r => r.label || r.name }, { title: "Eingehängt unter", get: r => r.mounts.join(", ") || "–" }, { title: "Dateisystem", get: r => r.fstype }, { title: "Größe", cls: "num", get: r => core.size(r.size), sort: r => Number(r.size) }, { title: "Frei", cls: "num", get: r => r.free === null ? "" : core.size(r.free), sort: r => r.free === null ? -1 : r.free },
                { title: "Belegt", get: r => r.free === null ? "" : Math.round(100 - 100 * r.free / r.size), sort: r => r.free === null ? -1 : 1 - r.free / r.size, show: r => { if (r.free === null) return ""; const p = Math.round(100 - 100 * r.free / r.size), i = h("i", { class: p >= 90 ? "full" : "" }); i.style.width = p + "%"; return [h("div", { class: "bar", role: "img", "aria-label": p + " Prozent belegt" }, i), h("small", null, p + " %")]; } }], commands: [{ icon: "refresh", label: "Aktualisieren", run: () => go() }] });
            const go = load(S, list, () => get().then(v => v.volumes));
            return list.el;
        };
        const disks = () => {
            const list = ui.list({ key: r => r.name, empty: "Keine Datenträger.", columns: [{ title: "Name", get: r => r.path || r.name }, { title: "Modell", get: r => r.model }, { title: "Medientyp", get: r => r.media }, { title: "Größe", cls: "num", get: r => core.size(r.size), sort: r => Number(r.size) }], commands: [{ icon: "refresh", label: "Aktualisieren", run: () => go() }] });
            const go = load(S, list, () => get().then(v => v.disks));
            return list.el;
        };
        return [TITLE("Speicher"), ui.tabs([["Volumes", volumes], ["Datenträger", disks], ["Speicherreplikat", () => window.haViews.drbd(S)], ["SAN / NVMe-oF", () => window.haViews.san(S)]])];
    } });

    // ---- Virtuelle Computer ----------------------------------------------------------------
    tools.push({ id: "vms", title: "Virtuelle Computer", icon: "server", open(S) {
        const run = cli(S, "ice2k-hv"), OFF = 0, RUNNING = 1, PAUSED = 2, SAVED = 3;
        const is = (...p) => r => one(r) && p.includes(r[0].phase);
        const act = (verb, text) => r => S.busy(run([verb, r[0].id])).then(() => { ui.toast("\"" + r[0].name + "\" " + text); setTimeout(go, 800); }, ex => { ui.fail(ex); go(); });
        const list = ui.list({ key: r => r.id, empty: "Keine virtuellen Computer.", columns: [{ title: "Name", get: r => r.name }, { title: "Status", get: r => r.state, show: r => h("span", { class: r.phase === RUNNING ? "st-good" : r.phase === PAUSED ? "st-warn" : "" }, r.state) }, { title: "CPU", cls: "num", get: r => r.phase === RUNNING ? r.cpu + " %" : "", sort: r => r.cpu }, { title: "Arbeitsspeicher", cls: "num", get: r => r.memory ? core.size(r.memory * 1048576) : "", sort: r => r.memory }, { title: "Betriebszeit", cls: "num", get: r => r.uptime >= 0 ? core.duration(r.uptime) : "", sort: r => r.uptime }, { title: "Knoten", get: r => r.node }],
            commands: [{ icon: "start", label: "Starten", on: is(OFF, SAVED), run: act("start", "wird gestartet.") }, { icon: "power", label: "Herunterfahren", on: is(RUNNING), run: r => ui.confirm("Herunterfahren", "Möchten Sie das Betriebssystem in \"" + r[0].name + "\" herunterfahren?", "Herunterfahren").then(ok => ok && act("shutdown", "wird heruntergefahren.")(r)) },
                { icon: "stop", label: "Ausschalten", on: is(RUNNING, PAUSED), run: r => ui.confirm("Ausschalten", "Das wirkt wie ein gezogener Netzstecker. In \"" + r[0].name + "\" können Daten verloren gehen.", "Ausschalten").then(ok => ok && act("off", "ist ausgeschaltet.")(r)) },
                { icon: "lock", label: "Speichern", on: is(RUNNING, PAUSED), run: act("save", "wird gespeichert.") }, { icon: "tasks", label: "Anhalten", on: is(RUNNING), run: act("pause", "ist angehalten.") }, { icon: "start", label: "Fortsetzen", on: is(PAUSED), run: act("resume", "läuft weiter.") },
                { icon: "copy", label: "Snapshot", on: is(OFF, RUNNING, PAUSED, SAVED), run: r => ui.panel({ title: "Snapshot erstellen", ok: "Erstellen", fields: [{ name: "name", label: "Name", value: r[0].name + " - (" + when(Date.now()).replace(/, /, " - ") + ")" }], check: v => v.name.trim() ? "" : "Geben Sie einen Namen ein.", run: v => run(["snapshot", r[0].id, v.name.trim()]) }).then(ok => { if (ok) { ui.toast("Der Snapshot wurde erstellt."); list.refresh(); } }) },
                { icon: "refresh", label: "Aktualisieren", run: () => go() }],
            detail: r => {
                const box = h("div", null, "Wird geladen ...");
                run(["snapshots", r.id]).then(t => {
                    const s = JSON.parse(t || "[]");
                    const link = (text, fn) => h("a", { role: "button", tabindex: "0", onclick: fn, onkeydown: ev => { if (ev.key === "Enter") fn(); } }, text);
                    ui.fill(box, s.length ? s.map(x => h("div", null, when(x.time * 1000) + "  " + x.name + (x.current ? " (aktuell)" : "") + "  ",
                        link("anwenden", () => ui.confirm("Snapshot anwenden", "\"" + r.name + "\" wird auf den Stand von \"" + x.name + "\" zurückgesetzt. Alles seitdem geht verloren.", "Anwenden", () => run(["apply", r.id, x.key])).then(ok => ok && go())), "  ",
                        link("löschen", () => ui.confirm("Snapshot löschen", "Der jetzige Zustand des Computers ändert sich nicht. Zurück zu \"" + x.name + "\" geht danach nicht mehr.", "Löschen", () => run(["delete-snapshot", r.id, x.key])).then(ok => ok && list.refresh())))) : "Keine Snapshots.");
                }, ex => { box.textContent = ui.message(ex); });
                return [h("h3", null, r.name + ": Snapshots"), box];
            } });
        const get = () => run(["list"]).then(t => JSON.parse(t).vms), go = load(S, list, get);
        return [TITLE("Virtuelle Computer"), list.el];
    } });

    // ---- Terminal -----------------------------------------------------------------------------------------------------------
    // Cockpits eigenes Terminal im Rahmen, siehe remote.js
    tools.push({ id: "terminal", title: "Terminal", icon: "terminal", open(S) { return [TITLE("Terminal"), remote.frame(S.host || "localhost", "system/terminal", "Terminal")]; } });

    // ---- Updates --------------------------------------------------------------------------------------------------------------
    tools.push({ id: "updates", title: "Updates", icon: "updates", open(S) {
        const job = h("div");
        let found = [];
        const list = ui.list({ key: r => r.name, empty: "Der Server ist auf dem neuesten Stand.", columns: [{ title: "Name", get: r => r.name }, { title: "Installiert", get: r => r.from }, { title: "Neu", get: r => r.to }, { title: "Art", get: r => r.security ? "Sicherheitsupdate" : "Update", show: r => h("span", { class: r.security ? "st-warn" : "" }, r.security ? "Sicherheitsupdate" : "Update") }, { title: "Quelle", get: r => r.source }],
            commands: [{ icon: "refresh", label: "Nach Updates suchen", run: () => S.busy(S.run(["apt-get", "-q", "update"])).then(() => { ui.toast("Die Paketlisten sind aktuell."); go(); }, ui.fail) },
                { icon: "down", label: "Updates installieren", on: () => found.length > 0, run: () => ui.confirm("Updates installieren", [found.length + " Pakete werden aktualisiert. Betroffene Dienste starten dabei neu. Ihre geänderten Konfigurationsdateien bleiben unverändert."], "Installieren").then(async ok => { if (ok) ui.fill(job, await packageJob(S, "Updates installieren", ["apt-get", "-y", "-o", "Dpkg::Options::=--force-confdef", "-o", "Dpkg::Options::=--force-confold", "dist-upgrade"])); }).catch(ui.fail) }] });
        const go = load(S, list, () => S.run(["apt-get", "-s", "dist-upgrade"]).then(t => found = core.updates(t)));
        return [TITLE("Updates"), list.el, job];
    } });
})();
