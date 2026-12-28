// remote.js -- andere Server: verbinden (Schlüssel bestätigen, Kennwort,
// Administratorzugriff) und Cockpit-Seiten im Rahmen auf sie richten.
(function () {
    "use strict";
    const remote = window.remote = {};

    // Ein Versuch: Der Kanal "echo" tut nichts, baut aber die Verbindung auf.
    // Sie bleibt für alle folgenden Aufrufe mit demselben Namen bestehen.
    function attempt(host, options) {
        return new Promise((resolve, reject) => {
            const c = cockpit.channel(Object.assign({ payload: "echo", host }, options));
            c.addEventListener("ready", () => { resolve(); c.close(); });
            c.addEventListener("close", (ev, o) => reject(o));
        });
    }

    // Schlüssel eines unbekannten Servers zeigen und nach Bestätigung eintragen
    async function trust(host, home) {
        let o = null;
        try { await attempt(host, { session: "private" }); } catch (ex) { o = ex; }
        if (!o || o.problem !== "unknown-hostkey" || !o["host-key"]) throw o || { problem: "unknown-host" };
        return ui.confirm("Server zum ersten Mal verbinden", ["\"" + host + "\" hat diesen Fingerabdruck:", ui.h("pre", null, o["host-fingerprint"] || ""), "Vergleichen Sie ihn mit dem, den der Server selbst anzeigt: ssh-keygen -lf /etc/ssh/ssh_host_ed25519_key.pub. Stimmt er nicht überein, brechen Sie ab."], "Vertrauen",
            () => cockpit.spawn(["sh", "-c", "umask 077; mkdir -p \"$1/.ssh\" && printf '%s\\n' \"$2\" >> \"$1/.ssh/known_hosts\"", "sh", home, o["host-key"]], { err: "message" }));
    }

    // Liefert true, wenn die Verbindung steht, false bei Abbruch
    remote.connect = async function (host, home, user) {
        for (let asked = false; ;) {
            try { await attempt(host, {}); return true; } catch (ex) {
                if (ex.problem === "invalid-hostkey") throw new Error("Der Server zeigt einen anderen Schlüssel als beim letzten Mal. Wurde er neu installiert, entfernen Sie den alten Eintrag mit ssh-keygen -R. Sonst könnte sich jemand dazwischengeschaltet haben.");
                if (ex.problem === "unknown-host" && !asked) { asked = true; if (!await trust(host, home)) return false; continue; }
                if (ex.problem !== "authentication-failed") throw ex;
                const who = host.includes("@") ? host.split("@")[0] : user;
                return ui.panel({ title: "Anmelden an " + host, ok: "Anmelden", text: "Das Kennwort wird nur für diese Sitzung verwendet und nicht gespeichert.", fields: [{ name: "pw", label: "Kennwort von " + who, type: "password" }, { name: "admin", label: "Mit Administratorzugriff (sudo)", type: "check", value: true }],
                    run: v => attempt(host, { password: v.pw, "init-superuser": v.admin ? "any" : "none" }).catch(x => { throw x.problem === "authentication-failed" ? new Error("Der Server hat die Anmeldung abgelehnt. Prüfen Sie Kennwort und Benutzername. Lässt der Server keine Kennwörter zu, brauchen Sie einen SSH-Schlüssel.") : x; }) });
            }
        }
    };

    // ---- Seiten im Rahmen --------------------------------------------------------
    // Eine Seite mit dem Fensternamen "cockpit1:..." schickt ihre Nachrichten an
    // uns statt an den Webserver. Wir reichen sie weiter und tragen dabei den
    // Server ein. So kommt immer die hier installierte Seite zum Zug, nie Code
    // vom anderen Server.
    const frames = new Map();
    let seed = 0, ready = false;
    const send = (f, m) => f.contentWindow && f.contentWindow.postMessage(m, cockpit.transport.origin);
    function start() {
        ready = true;
        cockpit.transport.filter((message, channel, control) => {
            channel = channel || (control && control.channel);
            if (!channel) return true;
            for (const [f, r] of frames) if (String(channel).startsWith(r.seed)) { send(f, message); return false; }
            return true;
        });
        window.addEventListener("message", ev => {
            if (ev.origin !== cockpit.transport.origin) return;
            const e = [...frames].find(x => x[0].contentWindow === ev.source);
            if (!e) return;
            const [f, r] = e, m = ev.data;
            if (typeof m !== "string" || m[0] !== "\n") { if (m.length !== 0) cockpit.transport.inject(m, true); return; }
            const c = JSON.parse(m);
            if (c.command === "init") { send(f, "\n" + JSON.stringify(Object.assign({}, cockpit.transport.options, { command: "init", version: 1, host: r.host, "channel-seed": r.seed }))); return; }
            if (!c.channel || !String(c.channel).startsWith(r.seed)) return;      // Fenstertitel, Sprünge, Abmelden: nicht hier
            if (c.command === "open") { c.host = r.host; c.group = r.seed; }
            cockpit.transport.inject("\n" + JSON.stringify(c), true);
        });
    }
    remote.frame = function (host, page, title) {
        if (!ready) start();
        const f = ui.h("iframe", { class: "term", title, name: "cockpit1:" + host + "/" + page, src: "../" + page + ".html" });
        frames.set(f, { host, seed: "wac" + (++seed) + "!" });
        return f;
    };
    // Verlassene Rahmen: offene Kanäle (z.B. die Shell) beenden. Ohne Servernamen,
    // sonst trennt Cockpit gleich die ganze Verbindung.
    remote.sweep = function () {
        for (const [f, r] of frames) if (!f.isConnected) { frames.delete(f); cockpit.transport.inject("\n" + JSON.stringify({ command: "kill", group: r.seed }), true); }
    };
})();
