// core.js -- Auswertung der Systembefehle, ohne Browser und ohne Cockpit.
// Tests: node tests/test_core.js
(function (root) {
    "use strict";
    const core = {};

    // Größen wie unter Windows: 1 KB = 1024 Byte
    core.size = function (n) {
        n = Number(n);
        if (!isFinite(n) || n < 0) return "";
        const u = ["Bytes", "KB", "MB", "GB", "TB", "PB"];
        let i = 0;
        while (n >= 1024 && i < u.length - 1) { n /= 1024; i++; }
        return n.toLocaleString("de-DE", { maximumFractionDigits: i && n < 100 ? 1 : 0 }) + " " + u[i];
    };

    core.duration = function (sec) {
        sec = Math.floor(Number(sec));
        if (!(sec >= 0)) return "";
        const d = Math.floor(sec / 86400), h = Math.floor(sec % 86400 / 3600), m = Math.floor(sec % 3600 / 60), s = sec % 60;
        const p = x => String(x).padStart(2, "0");
        return d + ":" + p(h) + ":" + p(m) + ":" + p(s);
    };

    // Ausgabe eines Sammelskripts: "@@name" leitet einen Abschnitt ein
    core.sections = function (text) {
        const o = {};
        let cur = null;
        for (const l of text.split("\n")) {
            if (l.startsWith("@@")) { cur = l.slice(2).trim(); o[cur] = []; } else if (cur !== null) o[cur].push(l);
        }
        for (const k in o) o[k] = o[k].join("\n").replace(/\n+$/, "");
        return o;
    };

    core.keyValues = function (text, sep = "=") {
        const o = {};
        for (const l of text.split("\n")) {
            const i = l.indexOf(sep);
            if (i > 0) o[l.slice(0, i).trim()] = l.slice(i + sep.length).trim().replace(/^"(.*)"$/, "$1");
        }
        return o;
    };

    // ---- Leistung ----------------------------------------------------------
    // /proc/stat, /proc/meminfo, /proc/net/dev, /proc/diskstats
    core.sample = function (s) {
        const r = { cpu: null, mem: null, net: { rx: 0, tx: 0 }, disk: { read: 0, write: 0 } };
        const c = /^cpu\s+(.*)$/m.exec(s.stat || "");
        if (c) {
            const v = c[1].split(/\s+/).map(Number);
            // guest steckt schon in user; iowait zählt als Leerlauf
            r.cpu = { idle: v[3] + (v[4] || 0), total: v.slice(0, 8).reduce((a, b) => a + b, 0) };
        }
        const m = core.keyValues(s.meminfo || "", ":");
        if (m.MemTotal) r.mem = { total: parseInt(m.MemTotal) * 1024, available: parseInt(m.MemAvailable) * 1024 };
        for (const l of (s.netdev || "").split("\n")) {
            const x = /^\s*([^:\s]+):\s*(.*)$/.exec(l);
            if (!x || x[1] === "lo" || /^(veth|docker|br-|virbr|tap|vnet)/.test(x[1])) continue;
            const v = x[2].split(/\s+/).map(Number);
            r.net.rx += v[0]; r.net.tx += v[8];
        }
        for (const l of (s.diskstats || "").split("\n")) {
            const v = l.trim().split(/\s+/);
            if (v.length < 11 || !/^(sd[a-z]+|vd[a-z]+|xvd[a-z]+|hd[a-z]+|nvme\d+n\d+|mmcblk\d+)$/.test(v[2])) continue;
            r.disk.read += Number(v[5]) * 512; r.disk.write += Number(v[9]) * 512;
        }
        return r;
    };
    core.cpuPercent = function (a, b) {
        if (!a || !b || b.total <= a.total) return null;
        return Math.min(100, Math.max(0, 100 * (1 - (b.idle - a.idle) / (b.total - a.total))));
    };

    // ---- Dienste -----------------------------------------------------------
    const ACTIVE = { active: "Wird ausgeführt", inactive: "Beendet", failed: "Fehlgeschlagen", activating: "Wird gestartet", deactivating: "Wird beendet", reloading: "Wird neu geladen" };
    const START = { enabled: "Automatisch", "enabled-runtime": "Automatisch", static: "Bei Bedarf", indirect: "Bei Bedarf", generated: "Automatisch", alias: "Alias", disabled: "Manuell", masked: "Deaktiviert", "masked-runtime": "Deaktiviert", transient: "Vorübergehend" };
    core.services = function (units, files) {
        const start = {};
        for (const f of files) start[f.unit_file] = f.state;
        const seen = new Set(), out = [];
        const add = (unit, description, active, sub) => {
            if (seen.has(unit)) return;
            seen.add(unit);
            let st = start[unit];
            if (st === undefined && unit.includes("@")) st = start[unit.replace(/@.*\./, "@.")];
            out.push({ unit, name: unit.replace(/\.service$/, ""), description: description || "", active, status: ACTIVE[active] || active, sub: sub || "", state: st || "", start: START[st] || st || "" });
        };
        for (const u of units) if (u.load !== "not-found" && u.unit) add(u.unit, u.description, u.active, u.sub);
        // installiert, aber nicht geladen
        for (const f of files) if (!f.unit_file.includes("@.") && f.state !== "alias") add(f.unit_file, "", "inactive", "");
        return out.sort((a, b) => a.name.localeCompare(b.name, "de"));
    };

    // ---- Ereignisse ----------------------------------------------------------
    core.level = function (p) {
        p = Number(p);
        return p <= 2 ? "Kritisch" : p === 3 ? "Fehler" : p === 4 ? "Warnung" : p === 7 ? "Ausführlich" : "Informationen";
    };
    core.events = function (text) {
        const out = [];
        for (const l of text.split("\n")) {
            if (!l) continue;
            let j;
            try { j = JSON.parse(l); } catch (e) { continue; }
            let msg = j.MESSAGE;
            if (Array.isArray(msg)) msg = msg.every(x => typeof x === "number") ? new TextDecoder().decode(new Uint8Array(msg)) : msg.join("\n");
            out.push({ cursor: j.__CURSOR, time: Number(j.__REALTIME_TIMESTAMP) / 1000, level: core.level(j.PRIORITY === undefined ? 6 : j.PRIORITY),
                       source: j.SYSLOG_IDENTIFIER || j._COMM || (j._TRANSPORT === "kernel" ? "kernel" : ""), unit: j._SYSTEMD_UNIT || "", pid: j._PID || "",
                       user: j._UID || "", message: msg === null || msg === undefined ? "" : String(msg) });
        }
        return out;
    };

    // ---- Prozesse: "ps -eo pid=,user:32=,pcpu=,rss=,nlwp=,etimes=,comm:64=,args=" ----
    core.processes = function (text) {
        const out = [];
        for (const l of text.split("\n")) {
            const m = /^\s*(\d+)\s+(\S+)\s+([\d.]+)\s+(\d+)\s+(\d+)\s+(\d+)\s(.{64})\s?(.*)$/.exec(l);
            if (m) out.push({ pid: +m[1], user: m[2], cpu: +m[3], memory: +m[4] * 1024, threads: +m[5], age: +m[6], name: m[7].trim(), command: m[8] });
        }
        return out;
    };

    // ---- Dateien: find -printf '%y\t%s\t%T@\t%M\t%u\t%g\t%f\0' ----------------
    core.files = function (text) {
        const out = [];
        for (const e of text.split("\0")) {
            const v = e.split("\t");
            if (v.length < 7) continue;
            out.push({ type: v[0], size: +v[1], time: +v[2] * 1000, mode: v[3], owner: v[4], group: v[5], name: v.slice(6).join("\t") });
        }
        return out.sort((a, b) => (a.type !== "d") - (b.type !== "d") || a.name.localeCompare(b.name, "de"));
    };
    // Pfad zusammensetzen und bereinigen; bleibt immer absolut
    core.path = function (base, name) {
        const p = [];
        for (const x of (name.startsWith("/") ? name : base + "/" + name).split("/")) { if (!x || x === ".") continue; if (x === "..") p.pop(); else p.push(x); }
        return "/" + p.join("/");
    };
    core.validFileName = n => n !== "" && n !== "." && n !== ".." && !/[\/\0]/.test(n);

    // ---- Benutzer und Gruppen --------------------------------------------------
    core.accounts = function (passwd, group, shadow) {
        const locked = {}, groups = [], users = [], byGid = {};
        for (const l of (shadow || "").split("\n")) { const v = l.split(":"); if (v.length > 1) locked[v[0]] = v[1].startsWith("!") && v[1] !== "!" ? "locked" : /^[*!]/.test(v[1]) ? "none" : ""; }
        for (const l of group.split("\n")) {
            const v = l.split(":");
            if (v.length < 4) continue;
            const g = { name: v[0], gid: +v[2], members: v[3] ? v[3].split(",") : [] };
            groups.push(g); byGid[g.gid] = g;
        }
        for (const l of passwd.split("\n")) {
            const v = l.split(":");
            if (v.length < 7) continue;
            const uid = +v[2];
            if (uid !== 0 && (uid < 1000 || uid >= 60000)) continue;
            const primary = byGid[v[3]];
            users.push({ name: v[0], uid, fullName: v[4].split(",")[0], home: v[5], shell: v[6], state: locked[v[0]] || "",
                         groups: (primary ? [primary.name] : []).concat(groups.filter(g => g.members.includes(v[0]) && g !== primary).map(g => g.name)) });
        }
        const by = (a, b) => a.name.localeCompare(b.name, "de");
        return { users: users.sort(by), groups: groups.sort(by) };
    };
    core.validAccount = n => /^[a-z_][a-z0-9_-]{0,31}$/.test(n);

    // ---- Updates: "apt-get -s dist-upgrade" --------------------------------------
    core.updates = function (text) {
        const out = [];
        for (const l of text.split("\n")) {
            const m = /^Inst (\S+) (?:\[([^\]]*)\] )?\((\S+) (.*?)(?: \[[^\]]*\])?\)/.exec(l);
            if (m) out.push({ name: m[1], from: m[2] || "(neu)", to: m[3], source: m[4], security: /-security\b|Security/.test(m[4]) });
        }
        return out;
    };
    core.removals = text => text.split("\n").map(l => /^(?:Remv|Purg) (\S+)/.exec(l)).filter(Boolean).map(m => m[1]);

    // ---- Speicher ------------------------------------------------------------------
    core.volumes = function (json) {
        const disks = [], volumes = [];
        const walk = (d, disk) => {
            const mounts = (d.mountpoints || [d.mountpoint]).filter(Boolean);
            if (["disk", "mpath"].includes(d.type)) { disks.push({ name: d.name, path: d.path, size: d.size, model: (d.model || "").trim(), media: d.rota === true || d.rota === "1" ? "HDD" : "SSD" }); disk = d.name; }
            if ((d.fstype || (mounts.length && d.fssize)) && !["crypto_LUKS", "LVM2_member", "linux_raid_member"].includes(d.fstype))
                volumes.push({ name: d.name, label: d.label || "", disk: disk || "", fstype: d.fstype || "", size: d.fssize || d.size, free: d.fsavail === null || d.fsavail === undefined ? null : +d.fsavail, mounts });
            for (const c of d.children || []) walk(c, disk);
        };
        for (const d of (json.blockdevices || [])) if (d.type !== "loop" && !/^(zram|ram)/.test(d.name)) walk(d, null);
        const seen = new Set();
        return { disks, volumes: volumes.filter(v => !seen.has(v.name) && seen.add(v.name)) };
    };

    // ---- Netzwerke: "ip -j addr" -------------------------------------------------------
    core.networks = function (addr, route) {
        const gw = {};
        for (const r of route || []) if (r.dst === "default" && !gw[r.dev]) gw[r.dev] = r.gateway;
        return addr.filter(i => i.link_type !== "loopback" && !/^veth/.test(i.ifname)).map(i => ({
            name: i.ifname, mac: i.address || "", up: (i.flags || []).includes("LOWER_UP") || i.operstate === "UP", mtu: i.mtu, gateway: gw[i.ifname] || "",
            v4: (i.addr_info || []).filter(a => a.family === "inet").map(a => a.local + "/" + a.prefixlen),
            v6: (i.addr_info || []).filter(a => a.family === "inet6").map(a => a.local + "/" + a.prefixlen) }));
    };

    // ---- Freigaben: "testparm -s" ---------------------------------------------------------
    core.shares = function (text) {
        const out = [];
        let cur = null;
        for (const l of text.split("\n")) {
            const s = /^\[(.+)\]\s*$/.exec(l);
            if (s) { cur = { name: s[1], path: "", comment: "", readonly: true }; if (!/^(global|homes|printers|print\$)$/i.test(s[1])) out.push(cur); continue; }
            const m = /^\s+(.+?)\s*=\s*(.*)$/.exec(l);
            if (!m || !cur) continue;
            if (m[1] === "path") cur.path = m[2]; else if (m[1] === "comment") cur.comment = m[2]; else if (m[1] === "read only") cur.readonly = !/^no$/i.test(m[2]);
        }
        return out;
    };

    // smb.conf mit geänderter, neuer (old leer) oder gelöschter (now leer)
    // Freigabe. Zeilen, die hier nicht einstellbar sind, bleiben stehen.
    core.editShare = function (text, old, now) {
        const ours = ["path", "directory", "comment", "read only", "writeable", "writable", "write ok"], out = [];
        const own = now && ["\tpath = " + now.path].concat(now.comment ? ["\tcomment = " + now.comment] : [], "\tread only = " + (now.readonly ? "yes" : "no"));
        let inside = false, found = false;
        for (const l of text.replace(/\n$/, "").split("\n")) {
            const s = /^\s*\[(.+)\]\s*$/.exec(l);
            if (s) {
                inside = !!old && s[1].trim().toLowerCase() === old.toLowerCase();
                if (inside) { found = true; if (now) out.push("[" + now.name + "]", ...own); continue; }
            } else if (inside) {
                if (!now) { if (!/^\s*[#;]/.test(l)) continue; } else if (ours.includes(l.split("=")[0].trim().toLowerCase())) continue;
            }
            out.push(l);
        }
        if (old && !found) return null;
        if (!old) out.push("", "[" + now.name + "]", ...own);
        return out.join("\n") + "\n";
    };
    core.shareProblem = function (v, taken) {
        if (!v.name.trim() || v.name.length > 80 || /[\[\]\/\\:*?"<>|;=,+\n%]/.test(v.name) || /^(global|homes|printers|print\$|netlogon|sysvol)$/i.test(v.name.trim())) return "Der Freigabename fehlt oder ist nicht erlaubt.";
        if (taken.some(t => t.toLowerCase() === v.name.trim().toLowerCase())) return "Eine Freigabe mit diesem Namen gibt es schon.";
        if (!/^\/./.test(v.path) || /[\n%]/.test(v.path) || /(^|\/)\.\.(\/|$)/.test(v.path)) return "Geben Sie einen vollständigen Pfad ein, zum Beispiel /srv/daten.";
        return /\n/.test(v.comment) ? "Die Beschreibung darf nur eine Zeile haben." : "";
    };

    // ---- Active Directory: Ausgabe von ldbsearch ---------------------------------------------
    core.ldif = function (text) {
        const out = [];
        let rec = null;
        const push = () => { if (rec && rec.dn) out.push(rec); rec = null; };
        for (const l of text.replace(/\r/g, "").replace(/\n /g, "").split("\n")) {
            if (!l) { push(); continue; }
            if (l[0] === "#") continue;
            const m = /^([^:]+):(:?) ?(.*)$/.exec(l);
            if (!m) continue;
            let v = m[3];
            if (m[2]) { try { v = new TextDecoder().decode(Uint8Array.from(atob(v), c => c.charCodeAt(0))); } catch (e) { continue; } }
            const k = m[1].toLowerCase();
            if (k === "dn") { push(); rec = { dn: v }; } else if (rec) (rec[k] = rec[k] || []).push(v);
        }
        push();
        return out;
    };
    core.directory = function (text) {
        const one = (r, k) => (r[k] || [""])[0];
        return core.ldif(text).map(r => {
            const cls = r.objectclass || [], uac = Number(one(r, "useraccountcontrol"));
            const type = cls.includes("computer") ? "Computer" : cls.includes("group") ? "Gruppe" : cls.includes("user") ? "Benutzer" : cls.includes("contact") ? "Kontakt" : cls.includes("organizationalUnit") ? "Organisationseinheit" : "Objekt";
            const parts = r.dn.split(/(?<!\\),/);
            return { dn: r.dn, type, system: one(r, "iscriticalsystemobject") === "TRUE", name: one(r, "name") || one(r, "ou") || one(r, "cn"), account: one(r, "samaccountname"), description: one(r, "description"), mail: one(r, "mail"),
                     enabled: type === "Benutzer" || type === "Computer" ? !(uac & 2) : null, members: r.member || [], memberOf: r.memberof || [],
                     folder: parts.slice(1).filter(p => !/^DC=/i.test(p)).map(p => p.replace(/^[^=]*=/, "")).reverse().join("/") };
        }).sort((a, b) => a.name.localeCompare(b.name, "de"));
    };

    // ---- DNS --------------------------------------------------------------
    core.validIp4 = s => /^(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})$/.test(s) && s.split(".").every(n => Number(n) < 256);
    core.validIp6 = s => /^[0-9a-f:.]+$/i.test(s) && s.includes(":") && !s.includes(":::") && (s.match(/::/g) || []).length < 2 && (s.includes("::") ? s.split(":").length <= 8 : s.split(":").length === 8);
    // Zeile für eine Zonendatei; { line } oder { error }. Zielnamen mit Punkt
    // gelten als vollständig und bekommen den Punkt am Ende.
    core.dnsLine = function (name, type, data) {
        const n = name.trim() || "@", d = data.trim(), bad = error => ({ error });
        const target = t => t.includes(".") && !t.endsWith(".") ? t + "." : t, host = t => /^[A-Za-z0-9_*]([A-Za-z0-9_.-]*)$/.test(t) && !t.includes("..");
        if (n !== "@" && !host(n)) return bad("Der Name darf nur Buchstaben, Ziffern, Punkte, Binde- und Unterstriche enthalten.");
        const p = d.split(/\s+/), num = x => /^\d{1,5}$/.test(x) && Number(x) < 65536;
        const line = x => ({ line: n + " IN " + type + " " + x });
        switch (type) {
        case "A": return core.validIp4(d) ? line(d) : bad("Geben Sie eine IPv4-Adresse ein, zum Beispiel 192.168.1.10.");
        case "AAAA": return core.validIp6(d) ? line(d) : bad("Geben Sie eine IPv6-Adresse ein, zum Beispiel 2001:db8::10.");
        case "CNAME": case "NS": case "PTR": return p.length === 1 && host(d) ? line(target(d)) : bad("Geben Sie den Namen des Ziels ein, zum Beispiel srv1.firma.example.");
        case "MX": return p.length === 2 && num(p[0]) && host(p[1]) ? line(p[0] + " " + target(p[1])) : bad("Geben Sie Priorität und Mailserver ein, zum Beispiel 10 mail.firma.example.");
        case "SRV": return p.length === 4 && p.slice(0, 3).every(num) && host(p[3]) ? line(p.slice(0, 3).join(" ") + " " + target(p[3])) : bad("Geben Sie Priorität, Gewichtung, Port und Ziel ein, zum Beispiel 0 5 5222 srv1.firma.example.");
        case "TXT": {
            if (!d || /[\n\r]/.test(d)) return bad("Geben Sie den Text ein.");
            if (/^"/.test(d)) return /^("([^"\\]|\\.)*"\s*)+$/.test(d) ? line(d) : bad("Der Text beginnt mit einem Anführungszeichen, das schließende fehlt.");
            // höchstens 255 Zeichen je Stück
            return line(d.match(/[^]{1,250}/g).map(x => "\"" + x.replace(/(["\\])/g, "\\$1") + "\"").join(" "));
        }
        default: return bad("Dieser Typ wird hier nicht unterstützt.");
        }
    };

    // ---- Active Directory ---------------------------------------------------
    // Meldungen von samba-tool auf den Satz kürzen, der zählt
    core.sambaError = function (text) {
        const lines = String(text).split("\n").map(l => l.trim()).filter(l => l && !/^(File |\^|Traceback|New Password|Retype Password|Weak crypto|Load smb|Loaded services)/i.test(l));
        const l = lines.find(x => /^ERROR/.test(x)) || lines[0] || "Unbekannter Fehler.";
        const m = l.replace(/^ERROR(\([^)]*\))?:\s*/, "").replace(/^uncaught exception - /, "").replace(/^Failed to [a-z ]+'[^']*':?\s*/i, "");
        if (/already (exists|in use)|Entry .* already/i.test(m)) return "Diesen Namen gibt es schon.";
        if (/check_password_restrictions|password (is too|does not meet)|constraint violation.*password|too short|complexity/i.test(m)) return "Das Kennwort entspricht nicht den Kennwortrichtlinien der Domäne (Länge, Komplexität oder Verlauf).";
        return m;
    };
    core.validSam = (s, group) => s.length > 0 && s.length <= (group ? 256 : 20) && !/["\/\\[\]:;|=,+*?<>@\n]/.test(s) && !/^[-\s.]|[\s.]$/.test(s);
    // DN ohne den Teil der Domäne, für --userou
    core.relativeDn = dn => dn.split(/(?<!\\),/).filter(p => !/^DC=/i.test(p)).join(",");

    // Fixed application protocol for the installed root workers. No shell,
    // paths or actions supplied by the remote server.
    const WORKERS = { cluster: ["clustermgr/worker.py", ["status","standby","unstandby","enable","disable"]],
                      smb: ["haops/smb_worker.py", ["status","start","stop"]], drbd: ["haops/drbd_worker.py", ["status"]], migration: ["haops/migration_worker.py", ["status","package-plan","package-apply","generate","authorize","revoke","preview","transfer","verify"]], jit: ["haops/jit_worker.py", ["status","plan","grant","revoke","install-plan","install-apply"]], container: ["haops/container_worker.py", ["status","packages-plan","packages-apply","docker-start","containers","images","volumes","networks","pull","container-action","resource-create","run-plan","run-apply","compose-list","projects","project-plan","project-apply","project-action"]] };
    core.haRequest = (kind, action, data = {}) => {
        if (!Object.hasOwn(WORKERS,kind) || !WORKERS[kind][1].includes(action)) throw new Error("Unbekannte Aktion.");
        return {args: ["/usr/bin/python3","-I","/usr/lib/ice2k/"+WORKERS[kind][0]], options: {admin:true,input:JSON.stringify({action,data})}};
    };
    core.haReply = text => {
        let v;
        try { v=JSON.parse(text); } catch (_) { throw new Error("Unbekannte Antwort des Verwaltungsdienstes."); }
        if (!v || v.ok !== true || !v.result || typeof v.result !== "object" || Array.isArray(v.result)) throw new Error("Status nicht verfügbar.");
        return v.result;
    };
    core.haReady = c => !!c && c.quorate === true && c.stonith_enabled === true && c.quorum_policy_safe === true && c.maintenance === false &&
        Array.isArray(c.nodes) && c.nodes.length >= 2 && c.nodes.every(n => n.unclean === false) &&
        Array.isArray(c.fence_devices) && Array.isArray(c.resources) &&
        c.resources.some(r => c.fence_devices.includes(r.id) && r.active === true && r.failed === false);
    core.containerRows = (engine,text) => {
        if (!["docker","podman"].includes(engine)) throw new Error("Unbekannte Container-Engine.");
        const data = engine === "docker" ? text.trim().split(/\n/).filter(Boolean).map(s => JSON.parse(s)) : JSON.parse(text);
        if (!Array.isArray(data)) throw new Error("Ungültige Container-Liste.");
        return data.map(r => {
            const id = String(r.ID || r.Id || r.id || "");
            if (!/^[a-f0-9]{12,64}$/.test(id)) throw new Error("Ungültige Container-ID.");
            const name = r.Names || r.Name || r.name;
            return {engine,id,name:Array.isArray(name) ? name.join(", ") : String(name || id),
                image:String(r.Image || r.ImageName || ""),state:String(r.State || "").toLowerCase(),status:String(r.Status || ""),ports:Array.isArray(r.Ports) ? r.Ports.map(p => [p.host_ip,p.host_port,p.container_port,p.protocol].filter(v=>v!==undefined&&v!==null&&v!=="").join(":")).join(", ") : String(r.Ports || "")};
        });
    };
    core.containerCommand = (engine,action,id) => {
        if (!["docker","podman"].includes(engine) || !["start","stop"].includes(action) || !/^[a-f0-9]{12,64}$/.test(id)) throw new Error("Ungültige Container-Aktion.");
        return [engine,action,id];
    };

    if (typeof module !== "undefined" && module.exports) module.exports = core;
    else root.core = core;
})(this);
