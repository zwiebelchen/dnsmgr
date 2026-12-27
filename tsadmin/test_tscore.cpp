#include "tscore.h"
#include <cstdio>
using namespace ts;
static int fails = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FEHLER Zeile %d: %s\n", __LINE__, #c); } } while (0)

static std::string join(const Args& a) { std::string s; for (auto& x : a) s += (s.empty() ? "" : " ") + x; return s; }

// xrdp 0.10 (sesexec, Socket je UID), SSH, Konsole und zwei RemoteApp-Sitzungen
static const char* TEXT =
	"@@ps\n"
	"  1 0 0 root 9000 ? 0::/init.scope /sbin/init\n"
	" 50 1 0 root 8000 ? 0::/system.slice/xrdp.service /usr/sbin/xrdp-sesman --nodaemon\n"
	" 60 50 0 root 500 ? 0::/user.slice/user-1001.slice/session-c3.scope /usr/libexec/xrdp/xrdp-sesexec\n"
	" 61 60 1001 lisa 500 ? 0::/user.slice/user-1001.slice/session-c3.scope /usr/lib/xorg/Xorg :12 -auth .Xauthority -config xrdp/xorg.conf\n"
	" 62 60 1001 lisa 499 ? 0::/user.slice/user-1001.slice/session-c3.scope /bin/sh /etc/xrdp/startwm.sh\n"
	" 63 60 1001 lisa 499 ? 0::/user.slice/user-1001.slice/session-c3.scope /usr/sbin/xrdp-chansrv\n"
	" 64 1 1001 lisa 400 ? 0::/user.slice/user-1001.slice/session-c3.scope /usr/bin/gvim datei mit leerzeichen\n"
	" 65 1 1001 lisa 400 ? 0::/user.slice/user-1001.slice/user@1001.service/x /usr/bin/pipewire\n"
	" 66 62 1001 lisa 400 ? 0::/x [sh] <defunct>\n"
	" 70 49 0 root 90 ? 0::/system.slice/xrdp.service /usr/sbin/xrdp --nodaemon\n"
	" 80 1 0 root 300 ? 0::/user.slice/user-0.slice/session-7.scope sshd: max [priv]\n"
	" 81 80 1002 max 300 pts/3 0::/user.slice/user-1002.slice/session-7.scope -bash\n"
	" 90 1 0 root 700 tty7 0::/user.slice/user-1003.slice/session-2.scope lightdm --session-child\n"
	" 91 90 1003 anna 700 ? 0::/user.slice/user-1003.slice/session-2.scope icewm-session\n"
	"100 1 1004 rail 200 ? 0::/user.slice/user-1004.slice/session-c9.scope /usr/local/bin/weston --backend=rdp-backend.so\n"
	"101 100 1004 rail 100 ? 0::/user.slice/user-1004.slice/session-c9.scope firefox\n"
	"@@names\n 60 xrdp-sesexec\n 61 Xorg\n 62 startwm.sh\n 63 xrdp-chansrv\n 81 bash\n100 weston\n101 Web Content\n"
	"@@unix\n"
	"u_str ESTAB 0 0 /run/xrdp/sockdir/1001/xrdp_display_12 700 * 701 users:((\"Xorg\",pid=61,fd=9))\n"
	"u_str ESTAB 0 0 * 701 * 700 users:((\"xrdp\",pid=70,fd=18))\n"
	"u_str ESTAB 0 0 * 1 * 2\n"
	"@@tcp\n"
	"0 0 [::ffff:192.168.40.5]:3389 [::ffff:192.168.40.77]:51000 users:((\"xrdp\",pid=70,fd=11)) bbr rto:204 rtt:1.5/0.7 bytes_sent:104857600 bytes_acked:1 bytes_received:2048 segs_out:900 segs_in:100 lastsnd:10 lastrcv:125000 lastack:1\n"
	"0 0 10.0.0.1:3389 10.0.0.9:40000 users:((\"weston\",pid=100,fd=11)) rtt:3/1 bytes_sent:5 bytes_received:6 segs_out:7 segs_in:8 lastrcv:1000\n"
	"@@listen\nLISTEN 0 2 *:3389 *:* users:((\"xrdp\",pid=49,fd=10))\nLISTEN 0 2 127.0.0.1:3350 0.0.0.0:* users:((\"xrdp-sesman\",pid=50,fd=10))\n"
	"@@logind\n"
	"Id=7\nName=max\nTimestamp=Sun 2026-12-27 10:11:12 CET\nTTY=\nRemote=yes\nRemoteHost=10.1.1.1\nService=sshd\nLeader=80\nType=tty\nClass=user\nState=active\nSeat=\n\n"
	"Id=c3\nName=lisa\nTimestamp=Sun 2026-12-27 10:11:12 CET\nTTY=\nRemote=no\nService=xrdp-sesman\nLeader=60\nType=x11\nClass=user\nState=active\nSeat=\n\n"
	"Id=2\nName=anna\nTimestamp=Sun 2026-12-27 09:00:00 CET\nTTY=tty7\nRemote=no\nService=lightdm\nLeader=90\nType=x11\nClass=user\nState=active\nSeat=seat0\n\n"
	"Id=c1\nName=lightdm\nTimestamp=\nTTY=\nRemote=no\nService=lightdm-greeter\nLeader=5\nType=x11\nClass=greeter\nState=closing\nSeat=seat0\n\n"
	"@@rail\n[\n  {\"user\": \"rail\", \"uid\": 1004, \"pid\": 100, \"started\": 1000, \"connected\": true, \"apps\": 1},\n"
	"  {\"user\": \"weg\", \"uid\": 1005, \"pid\": 999, \"started\": 1000, \"connected\": false, \"apps\": 2}\n]\n"
	"@@end\n";

static int find(const Snapshot& s, const std::string& user) { for (size_t i = 0; i < s.sessions.size(); i++) if (s.sessions[i].user == user) return (int)i; return -1; }
static int owner(const Snapshot& s, int pid) { for (auto& p : s.processes) if (p.pid == pid) return p.session; return -2; }

int main() {
	Snapshot s = build(TEXT, 100000);
	CHECK(s.complete && s.sessions.size() == 6);
	const int lisa = find(s, "lisa"), max = find(s, "max"), anna = find(s, "anna"), rail = find(s, "rail"), weg = find(s, "weg");
	CHECK(lisa > 0 && max > 0 && anna == 0 && rail > 0 && weg > 0);

	const Session& l = s.sessions[lisa];
	CHECK(l.kind == RDP && l.id == 12 && l.state == ACTIVE && l.connection == 70 && l.leader == 60 && l.program == 62);
	CHECK(l.client == "192.168.40.77" && l.sent == 104857600ULL && l.received == 2048 && l.packetsOut == 900 && l.idle == 125 && l.rtt == 1.5);
	CHECK(l.logon == 99500 && l.name == "RDP-Tcp#12");
	CHECK(owner(s, 64) == lisa);   // abgekoppelt, über die cgroup
	CHECK(owner(s, 65) == lisa);   // Benutzerdienst, über den Namen
	CHECK(owner(s, 66) == -2);     // Zombie
	CHECK(owner(s, 50) == -1 && owner(s, 70) == -1);
	CHECK(join(disconnectCommand(l)) == "kill -TERM 70" && join(logoffCommand(l)) == "kill -TERM 62");
	CHECK(join(resetCommand(s, lisa)) == "kill -KILL 61 62 63 64 65");   // nicht sesexec selbst

	const Session& m = s.sessions[max];
	CHECK(m.kind == SSH && m.client == "10.1.1.1" && m.tty == "pts/3" && owner(s, 81) == max);
	CHECK(!m.canDisconnect() && join(logoffCommand(m)) == "loginctl terminate-session 7");
	CHECK(messageCommand(s, max, "/x", "T", "a\x1b[2Jb").back() == "pts/3" && messageCommand(s, max, "/x", "T", "a\x1b[2Jb")[5] == "a[2Jb");

	const Session& a = s.sessions[anna];
	CHECK(a.kind == CONSOLE && a.id == 0 && a.name == "Console" && owner(s, 91) == anna);
	CHECK(messageCommand(s, anna, "/x", "T", "t").back() == "91");   // ohne den root-Prozess

	const Session& r = s.sessions[rail];
	CHECK(r.kind == RAIL && r.state == ACTIVE && r.client == "10.0.0.9" && r.comment == "1 Programm" && owner(s, 101) == rail);
	CHECK(!r.canDisconnect() && join(logoffCommand(r)) == "weston-rail-sessions --logoff rail");
	CHECK(s.sessions[weg].state == DISCONNECTED && s.sessions[weg].name.empty() && s.sessions[weg].comment == "2 Programme");
	const Session& li = s.sessions.back();
	CHECK(li.kind == LISTENER && li.comment == "Port 3389" && !li.canEnd() && !li.canMessage() && logoffCommand(li).empty());

	// Getrennt: Der Socket hat keine Gegenseite mehr.
	std::string t = TEXT;
	t.erase(t.find("u_str ESTAB 0 0 /run"), t.find("u_str ESTAB 0 0 * 1 * 2") - t.find("u_str ESTAB 0 0 /run"));
	Snapshot d = build(t, 100000);
	const Session& dl = d.sessions[find(d, "lisa")];
	CHECK(dl.state == DISCONNECTED && !dl.canDisconnect() && dl.canEnd() && dl.name.empty());
	CHECK(dl.key() == l.key());   // bleibt im Baum dieselbe Sitzung

	Snapshot empty = build("", 1);
	CHECK(empty.sessions.size() == 1 && empty.sessions[0].state == CONNECTED && !empty.complete);
	CHECK(idleText(-1) == "" && idleText(59) == "." && idleText(300) == "5" && idleText(4020) == "1:07" && idleText(2 * 86400 + 3 * 3600 + 900) == "2+03:15");
	printf("tscore: %d Prüfungen, %d Fehler\n", checks, fails);
	return fails != 0;
}
