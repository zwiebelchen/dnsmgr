-- mod_msnp.lua -- MSN Messenger Service für Prosody (ice2k)
--
-- Lässt die originalen Clients "MSN Messenger Service" 1.x/2.x (Windows
-- 2000, Protokoll MSNP2/MSNP3) an Prosody anmelden. Jeder angemeldete
-- MSN-Client wird in Prosody eine gewöhnliche XMPP-Sitzung (Ressource
-- "MSN Messenger"): Kontaktliste = Roster, Status = Presence, Nachrichten
-- = <message/>. MSN- und XMPP-Benutzer (Pidgin usw.) sehen sich also
-- gegenseitig, ohne dass es ein zweites Benutzerverzeichnis gibt.
--
-- Einbinden: im VirtualHost
--     modules_enabled = { "msnp" }
-- Das Modul ist global (ein Anschluss für alle Hosts, Vorgabe 1863);
-- angemeldet werden kann nur an Hosts, die es geladen haben.
--
-- Anmeldung: Die Clients melden sich mit MD5-Challenge an
-- (md5(challenge .. kennwort)). Dafür muss der Server das Kennwort im
-- Klartext kennen, Prosody speichert es aber nur als SCRAM-Hash bzw.
-- prüft es gegen Active Directory. Daher steht das "Messenger-Kennwort"
-- in einer eigenen Datei (msnp_password_file, Vorgabe
-- /etc/prosody/ice2k-msnp.passwd, Zeilen "benutzer@domäne:kennwort",
-- root:prosody 0640), die der Exchange System-Manager pflegt. Bei
-- authentication = "internal_plain" wird ersatzweise Prosodys Kennwort
-- genommen. Mit msnp_auth = "ctp" bietet der Server stattdessen die
-- Klartext-Anmeldung von MSNP2 an; dann gilt das normale XMPP-Kennwort
-- (auch aus AD), sofern der Client CTP beherrscht.
--
-- Weitere Optionen (global):
--     msnp_ports = { 1863 }
--     msnp_switchboard_address = "192.168.1.10"  -- sonst die Adresse,
--                                     -- unter der der Client uns erreicht hat
--
-- Das Protokoll ist unverschlüsselt (wie 1999) -- nur im LAN betreiben.

module:set_global();

local st = require "util.stanza";
local jid_util = require "util.jid";
local sm = require "core.sessionmanager";
local usermanager = require "core.usermanager";
local storagemanager = require "core.storagemanager";
local hashes = require "util.hashes";
local hex = require "util.hex";
local id = require "util.id";
local timer = require "util.timer";

local core_process_stanza = prosody.core_process_stanza;
local hosts = prosody.hosts;

local xmlns_roster = "jabber:iq:roster";
local xmlns_chatstates = "http://jabber.org/protocol/chatstates";
local xmlns_nick = "http://jabber.org/protocol/nick";
local xmlns_hints = "urn:xmpp:hints";

local RESOURCE = "MSN Messenger";
local DIALECTS = { "MSNP2", "MSNP3" }; -- MSNP2 bevorzugt (wie im IETF-Entwurf dokumentiert)
local MAX_PAYLOAD = 16384;
local RING_TIMEOUT = 90;

local auth_mode = module:get_option_string("msnp_auth", "md5"):lower();
local password_file = module:get_option_string("msnp_password_file", "/etc/prosody/ice2k-msnp.passwd");
local sb_address_opt = module:get_option_string("msnp_switchboard_address", nil);

local msn_hosts = {};     -- Hosts mit geladenem mod_msnp
local conns = {};         -- conn -> Zustand
local cookies = {};       -- Switchboard-Cookie -> { ns=..., kind="xfr"|"rng", sb=... }

---------------------------------------------------------------------------
-- Hilfsfunktionen

local function url_encode(s)
	return (s:gsub("[^%w%-%._~@]", function (c) return ("%%%02X"):format(c:byte()); end));
end

local function url_decode(s)
	return (s:gsub("%%(%x%x)", function (h) return string.char(tonumber(h, 16)); end));
end

local function split(line)
	local t = {};
	for w in line:gmatch("%S+") do t[#t+1] = w; end
	return t;
end

-- MSN-Kennung (E-Mail-Form) -> nackte JID, nur wenn gültig
local function handle_to_jid(handle)
	if not handle or #handle > 256 then return nil; end
	local j = jid_util.prep(handle);
	if not j then return nil; end
	local node, host, res = jid_util.split(j);
	if not node or not host or res then return nil; end
	return j;
end

local function new_cookie()
	return ("%d.%s"):format(os.time(), id.medium():gsub("[^%w]", "0"));
end

local function new_sessid()
	return tostring(math.random(10000000, 99999999));
end

-- Messenger-Kennwort aus der Datei (bei jeder Anmeldung frisch gelesen)
local function stored_password(user, host)
	local f = io.open(password_file, "r");
	if f then
		local want = user .. "@" .. host;
		for line in f:lines() do
			local j, pw = line:match("^([^:#%s][^:]*):(.*)$");
			if j and j:lower() == want then f:close(); return pw; end
		end
		f:close();
	end
	-- Ersatz: Prosody speichert das Kennwort im Klartext
	local provider = hosts[host] and hosts[host].users;
	if provider and provider.get_password then
		local ok, pw = pcall(provider.get_password, user);
		if ok and type(pw) == "string" then return pw; end
	end
	return nil;
end

local function store_for(host)
	return storagemanager.open(host, "msnp");
end

---------------------------------------------------------------------------
-- Status: MSN <-> XMPP

local state_out = {
	NLN = { };
	BSY = { show = "dnd", status = "Beschäftigt" };
	IDL = { show = "away", status = "Untätig" };
	BRB = { show = "away", status = "Bin gleich zurück" };
	AWY = { show = "away", status = "Abwesend" };
	PHN = { show = "away", status = "Telefoniere" };
	LUN = { show = "away", status = "Zum Essen" };
};

local function state_in(show, status)
	if status then
		for code, s in pairs(state_out) do
			if s.status == status and s.show == show then return code; end
		end
	end
	if show == "dnd" then return "BSY"; end
	if show == "away" or show == "xa" then return "AWY"; end
	return "NLN";
end

local show_rank = { NLN = 6, BSY = 5, PHN = 4, BRB = 3, LUN = 3, AWY = 2, IDL = 1 };

---------------------------------------------------------------------------
-- Senden an den Client

local function send_line(c, line)
	if c.closed then return; end
	module:log("debug", "MSNP %s <- %s", c.kind or "?", line);
	c.conn:write(line .. "\r\n");
end

local function send_msg(c, handle, nick, payload)
	if c.closed then return; end
	c.conn:write(("MSG %s %s %d\r\n"):format(handle, url_encode(nick), #payload) .. payload);
end

local function send_error(c, code, trid)
	send_line(c, trid and (code .. " " .. trid) or tostring(code));
end

local function close_conn(c)
	if c.closed then return; end
	c.closed = true;
	c.conn:close();
end

local function text_payload(body)
	body = body:gsub("\r?\n", "\r\n");
	return "MIME-Version: 1.0\r\n"
		.. "Content-Type: text/plain; charset=UTF-8\r\n"
		.. "X-MMS-IM-Format: FN=MS%20Sans%20Serif; EF=; CO=0; CS=0; PF=0\r\n"
		.. "\r\n" .. body;
end

local function typing_payload(handle)
	return "MIME-Version: 1.0\r\nContent-Type: text/x-msmsgscontrol\r\nTypingUser: "
		.. handle .. "\r\n\r\n\r\n";
end

---------------------------------------------------------------------------
-- Kontaktlisten aus dem Roster
--
-- FL (Kontaktliste)  = Abonnement "to"/"both" oder angefragt
-- AL (Zugelassen)    = Abonnement "from"/"both" oder vorab erlaubt
-- BL (Gesperrt)      = in unserem Speicher gesperrt
-- RL (Gegenliste)    = wer uns abonniert hat oder anfragt

local function contact_nick(c, j)
	local item = c.session.roster and c.session.roster[j];
	if item and item.name and item.name ~= "" then return item.name; end
	return c.nicks[j] or j;
end

local function compute_lists(c)
	local roster = c.session.roster or {};
	local data = c.data;
	local lists = { FL = {}, AL = {}, BL = {}, RL = {} };
	for j, item in pairs(roster) do
		if j then
			local sub = item.subscription;
			if sub == "to" or sub == "both" or item.ask == "subscribe" then lists.FL[j] = true; end
			if sub == "from" or sub == "both" then lists.AL[j] = true; lists.RL[j] = true; end
		end
	end
	local pending = roster[false] and roster[false].pending or {};
	for j in pairs(pending) do lists.RL[j] = true; end
	for j in pairs(data.allow or {}) do lists.AL[j] = true; end
	for j in pairs(data.block or {}) do lists.BL[j] = true; lists.AL[j] = nil; end
	return lists;
end

local function save_data(c)
	local ok, err = store_for(c.host):set(c.user, c.data);
	if not ok then module:log("warn", "Konnte MSN-Daten von %s nicht speichern: %s", c.jid, tostring(err)); end
end

local function next_serial(c)
	c.data.serial = (c.data.serial or 0) + 1;
	save_data(c);
	return c.data.serial;
end

local function sorted_keys(t)
	local k = {};
	for j in pairs(t) do k[#k+1] = j; end
	table.sort(k);
	return k;
end

-- Änderungen, die von außen kommen (Pidgin, Kontakt nimmt an, ...),
-- als ADD/REM mit TrID 0 melden.
local function sync_lists(c)
	if not c.lists or c.busy then return; end
	local now = compute_lists(c);
	for _, list in ipairs({ "FL", "AL", "BL", "RL" }) do
		for _, j in ipairs(sorted_keys(now[list])) do
			if not c.lists[list][j] then
				send_line(c, ("ADD 0 %s %d %s %s"):format(list, next_serial(c), j, url_encode(contact_nick(c, j))));
			end
		end
		for _, j in ipairs(sorted_keys(c.lists[list])) do
			if not now[list][j] then
				send_line(c, ("REM 0 %s %d %s"):format(list, next_serial(c), j));
			end
		end
	end
	c.lists = now;
end

---------------------------------------------------------------------------
-- XMPP-Seite: Stanzas, die Prosody an die Sitzung schickt

local function contact_state(c, j)
	local res = c.presence[j];
	if not res then return nil; end
	local best;
	for _, code in pairs(res) do
		if not best or show_rank[code] > show_rank[best] then best = code; end
	end
	return best;
end

local function find_sb(c, j)
	local any;
	for sb in pairs(c.sbs) do
		if sb.participants[j] then
			if sb.count == 1 then return sb; end
			any = any or sb;
		end
	end
	return any;
end

local function deliver_to_sb(sb, j, payload)
	if sb.conn_state ~= "ready" then
		sb.queue[#sb.queue+1] = { j, payload };
		return;
	end
	send_msg(sb, j, contact_nick(sb.ns, j), payload);
end

local function ring(c, j, payload)
	local sb = {
		kind = "sb", ns = c, participants = { [j] = true }, count = 1,
		queue = { { j, payload } }, conn_state = "ringing",
		sessid = new_sessid(), cookie = new_cookie(),
	};
	c.sbs[sb] = true;
	cookies[sb.cookie] = { ns = c, kind = "rng", sb = sb };
	send_line(c, ("RNG %s %s CKI %s %s %s"):format(sb.sessid, c.sb_address, sb.cookie, j, url_encode(contact_nick(c, j))));
	timer.add_task(RING_TIMEOUT, function ()
		if sb.conn_state == "ringing" then
			module:log("info", "%s hat die Unterhaltung mit %s nicht angenommen", c.jid, j);
			c.sbs[sb] = nil;
			cookies[sb.cookie] = nil;
		end
	end);
end

local function handle_message(c, stanza)
	local t = stanza.attr.type;
	if t == "error" or t == "groupchat" or t == "headline" then return; end
	local from = jid_util.bare(stanza.attr.from or "");
	if from == "" or from == c.jid then return; end
	local body = stanza:get_child_text("body");
	if body and body ~= "" then
		local payload = text_payload(body);
		local sb = find_sb(c, from);
		if sb then deliver_to_sb(sb, from, payload); else ring(c, from, payload); end
	elseif stanza:get_child("composing", xmlns_chatstates) then
		local sb = find_sb(c, from);
		if sb and sb.conn_state == "ready" then
			send_msg(sb, from, contact_nick(c, from), typing_payload(from));
		end
	end
end

local function handle_presence(c, stanza)
	local t = stanza.attr.type;
	local from = stanza.attr.from or "";
	local bare, _, res = jid_util.bare(from), nil, select(3, jid_util.split(from));
	if bare == c.jid then return; end
	if t == "subscribe" or t == "unsubscribe" or t == "subscribed" or t == "unsubscribed" then
		local nick = stanza:get_child_text("nick", xmlns_nick);
		if nick and nick ~= "" then c.nicks[bare] = nick; end
		sync_lists(c);
		return;
	end
	if t ~= nil and t ~= "unavailable" then return; end
	local before = contact_state(c, bare);
	if t == "unavailable" then
		if c.presence[bare] then
			c.presence[bare][res or ""] = nil;
			if not next(c.presence[bare]) then c.presence[bare] = nil; end
		end
	else
		local nick = stanza:get_child_text("nick", xmlns_nick);
		if nick and nick ~= "" then c.nicks[bare] = nick; end
		c.presence[bare] = c.presence[bare] or {};
		c.presence[bare][res or ""] = state_in(stanza:get_child_text("show"), stanza:get_child_text("status"));
	end
	local after = contact_state(c, bare);
	if not c.lists or not c.lists.FL[bare] or not c.state or c.state == "HDN" then return; end
	if after and after ~= before then
		if c.iln_trid then
			send_line(c, ("ILN %s %s %s %s"):format(c.iln_trid, after, bare, url_encode(contact_nick(c, bare))));
		else
			send_line(c, ("NLN %s %s %s"):format(after, bare, url_encode(contact_nick(c, bare))));
		end
	elseif not after and before then
		send_line(c, "FLN " .. bare);
	end
end

local function handle_iq(c, stanza)
	local t = stanza.attr.type;
	if t == "set" and stanza:get_child("query", xmlns_roster) then
		sync_lists(c);
		return; -- Roster-Push braucht keine Antwort
	end
	if t ~= "get" and t ~= "set" then return; end
	local reply;
	local q = stanza.tags[1];
	if t == "get" and q and q.attr.xmlns == "urn:xmpp:ping" then
		reply = st.reply(stanza);
	elseif t == "get" and q and q.attr.xmlns == "http://jabber.org/protocol/disco#info" then
		reply = st.reply(stanza):query("http://jabber.org/protocol/disco#info")
			:tag("identity", { category = "client", type = "pc", name = "MSN Messenger Service" }):up()
			:tag("feature", { var = "http://jabber.org/protocol/disco#info" }):up()
			:tag("feature", { var = xmlns_chatstates }):up();
	elseif t == "get" and q and q.attr.xmlns == "jabber:iq:version" then
		reply = st.reply(stanza):query("jabber:iq:version")
			:text_tag("name", "MSN Messenger Service (über ice2k mod_msnp)")
			:text_tag("version", c.dialect or "MSNP2");
	else
		reply = st.error_reply(stanza, "cancel", "service-unavailable");
	end
	core_process_stanza(c.session, reply);
end

local function on_stanza(c, stanza)
	if type(stanza) ~= "table" or not stanza.name then return true; end
	local ok, err = pcall(function ()
		if stanza.name == "message" then handle_message(c, stanza);
		elseif stanza.name == "presence" then handle_presence(c, stanza);
		elseif stanza.name == "iq" then handle_iq(c, stanza);
		end
	end);
	if not ok then module:log("error", "Fehler beim Umsetzen nach MSN für %s: %s", c.jid, tostring(err)); end
	return true;
end

---------------------------------------------------------------------------
-- Aktionen auf XMPP-Seite

local function xmpp(c, stanza)
	core_process_stanza(c.session, stanza);
end

local function send_own_presence(c)
	if c.state == "HDN" then
		if c.announced then
			c.announced = nil;
			xmpp(c, st.presence({ type = "unavailable" }));
		end
		return;
	end
	local s = state_out[c.state] or {};
	local p = st.presence();
	if s.show then p:text_tag("show", s.show); end
	if s.status then p:text_tag("status", s.status); end
	p:text_tag("priority", "0");
	p:tag("nick", { xmlns = xmlns_nick }):text(c.data.nick or c.user):up();
	c.announced = true;
	xmpp(c, p);
end

local function roster_set(c, j, name, remove)
	local iq = st.iq({ type = "set", id = "msnp" .. id.short() })
		:tag("query", { xmlns = xmlns_roster })
		:tag("item", { xmlns = xmlns_roster, jid = j, name = (not remove and name and name ~= j) and name or nil,
		               subscription = remove and "remove" or nil });
	xmpp(c, iq);
end

local function subscription(c, j, t)
	xmpp(c, st.presence({ to = j, type = t }));
end

local function maybe_drop_item(c, j)
	local item = c.session.roster and c.session.roster[j];
	if item and item.subscription == "none" and not item.ask
		and not (c.data.allow and c.data.allow[j]) then
		roster_set(c, j, nil, true);
	end
end

---------------------------------------------------------------------------
-- Notification Server

local ns = {};

function ns.VER(c, a)
	local offered = {};
	for i = 2, #a do offered[a[i]:upper()] = true; end
	for _, d in ipairs(DIALECTS) do
		if offered[d] then
			c.dialect = d;
			send_line(c, ("VER %s %s"):format(a[1], d));
			return;
		end
	end
	send_line(c, ("VER %s 0"):format(a[1]));
	close_conn(c);
end

function ns.INF(c, a)
	send_line(c, ("INF %s %s"):format(a[1], auth_mode == "ctp" and "CTP" or "MD5"));
end

local function login(c, trid)
	local session = sm.new_session(c.conn);
	session.host = c.host;
	session.ip = c.conn:ip();
	session.msnp = c;
	session.send = function (t) return on_stanza(c, t); end
	session.rawsend = function () return true; end
	session.close = function (self, reason)
		local cond = type(reason) == "table" and reason.condition or reason;
		send_line(c, cond == "conflict" and "OUT OTH" or "OUT SSD");
		close_conn(c);
		sm.destroy_session(self, "closed: " .. tostring(cond));
	end
	c.session = session;
	local ok, err = sm.make_authenticated(session, c.user);
	if ok then
		local _, etype, econd = sm.bind_resource(session, RESOURCE);
		if not session.full_jid then err = econd or etype or "bind"; ok = false; end
	end
	if not ok then
		module:log("warn", "MSN-Anmeldung von %s fehlgeschlagen: %s", c.jid, tostring(err));
		send_error(c, 500, trid);
		close_conn(c);
		return;
	end
	session.interested = true; -- Roster-Pushes (Änderungen aus Pidgin & Co.)
	c.data = store_for(c.host):get(c.user) or {};
	c.data.allow = c.data.allow or {};
	c.data.block = c.data.block or {};
	c.authed = true;
	module:log("info", "%s hat sich mit MSN Messenger (%s) von %s angemeldet", c.jid, c.dialect or "?", session.ip or "?");
	send_line(c, ("USR %s OK %s %s"):format(trid, c.jid, url_encode(c.data.nick or c.user)));
end

function ns.USR(c, a)
	local trid, pkg, step, value = a[1], a[2], a[3], a[4];
	if c.authed then send_error(c, 207, trid); return; end
	if step == "I" then
		local j = handle_to_jid(value);
		c.jid, c.user, c.host = nil, nil, nil;
		if j then
			local user, host = jid_util.split(j);
			if msn_hosts[host] and usermanager.user_exists(user, host) then
				c.jid, c.user, c.host = j, user, host;
			end
		end
		if pkg == "MD5" then
			c.challenge = ("%d.%d"):format(os.time(), math.random(100000000, 999999999));
			send_line(c, ("USR %s MD5 S %s"):format(trid, c.challenge));
		elseif pkg == "CTP" and auth_mode == "ctp" then
			send_line(c, ("USR %s CTP S"):format(trid));
		else
			send_error(c, 911, trid);
		end
		c.pkg = pkg;
	elseif step == "S" and c.pkg == pkg then
		local good = false;
		if c.user and pkg == "MD5" and c.challenge and value then
			local pw = stored_password(c.user, c.host);
			good = pw ~= nil and hex.encode(hashes.md5(c.challenge .. pw)) == value:lower();
		elseif c.user and pkg == "CTP" and auth_mode == "ctp" and value then
			good = usermanager.test_password(c.user, c.host, url_decode(value));
		end
		c.challenge = nil;
		if good then
			login(c, trid);
		else
			module:log("info", "MSN-Anmeldung fehlgeschlagen für %s von %s", a[4] and (c.jid or "?") or "?", c.conn:ip());
			send_error(c, 911, trid);
		end
	else
		send_error(c, 200, trid);
	end
end

local function need_auth(handler)
	return function (c, a)
		if not c.authed then send_error(c, 302, a[1]); return; end
		return handler(c, a);
	end
end

local function send_list(c, trid, list, serial)
	local items = sorted_keys(c.lists[list]);
	if #items == 0 then
		send_line(c, ("LST %s %s %d 0 0"):format(trid, list, serial));
	end
	for i, j in ipairs(items) do
		send_line(c, ("LST %s %s %d %d %d %s %s"):format(trid, list, serial, i, #items, j, url_encode(contact_nick(c, j))));
	end
end

ns.SYN = need_auth(function (c, a)
	local trid = a[1];
	c.lists = compute_lists(c);
	-- Immer vollständig senden: Pidgin & Co. ändern den Roster an uns vorbei.
	local serial = math.max(c.data.serial or 0, tonumber(a[2]) or 0) + 1;
	c.data.serial = serial;
	save_data(c);
	send_line(c, ("SYN %s %d"):format(trid, serial));
	send_line(c, ("GTC %s %d %s"):format(trid, serial, c.data.gtc or "A"));
	send_line(c, ("BLP %s %d %s"):format(trid, serial, c.data.blp or "AL"));
	for _, list in ipairs({ "FL", "AL", "BL", "RL" }) do send_list(c, trid, list, serial); end
end);

ns.LST = need_auth(function (c, a)
	local list = a[2];
	c.lists = c.lists or compute_lists(c);
	if not c.lists[list] then send_error(c, 201, a[1]); return; end
	send_list(c, a[1], list, c.data.serial or 0);
end);

ns.GTC = need_auth(function (c, a)
	if a[2] ~= "A" and a[2] ~= "N" then send_error(c, 201, a[1]); return; end
	c.data.gtc = a[2];
	send_line(c, ("GTC %s %d %s"):format(a[1], next_serial(c), a[2]));
end);

ns.BLP = need_auth(function (c, a)
	if a[2] ~= "AL" and a[2] ~= "BL" then send_error(c, 201, a[1]); return; end
	c.data.blp = a[2];
	send_line(c, ("BLP %s %d %s"):format(a[1], next_serial(c), a[2]));
end);

ns.CHG = need_auth(function (c, a)
	local trid, state = a[1], a[2];
	if state ~= "HDN" and not state_out[state] then send_error(c, 201, trid); return; end
	local first = c.state == nil or (c.state == "HDN" and state ~= "HDN");
	c.lists = c.lists or compute_lists(c);
	c.state = state;
	send_line(c, ("CHG %s %s"):format(trid, state));
	if first and state ~= "HDN" then
		-- schon bekannte Kontakte sofort melden
		for _, j in ipairs(sorted_keys(c.lists.FL)) do
			local s = contact_state(c, j);
			if s then send_line(c, ("ILN %s %s %s %s"):format(trid, s, j, url_encode(contact_nick(c, j)))); end
		end
		c.iln_trid = trid; -- Antworten auf die Proben kommen sofort (lokale Kontakte)
		send_own_presence(c);
		c.iln_trid = nil;
	else
		send_own_presence(c);
	end
end);

ns.REA = need_auth(function (c, a)
	local trid, handle, name = a[1], a[2], a[3];
	if not handle or not name then send_error(c, 201, trid); return; end
	local newname = url_decode(name);
	if #newname > 129 or newname:find("[%c]") then send_error(c, 209, trid); return; end
	local j = handle_to_jid(handle);
	if j == c.jid then
		c.data.nick = newname;
		if c.state then send_own_presence(c); end
	elseif j and c.session.roster[j] then
		c.busy = true;
		roster_set(c, j, newname);
		c.busy = nil;
		c.lists = compute_lists(c);
	else
		send_error(c, 216, trid); return;
	end
	send_line(c, ("REA %s %d %s %s"):format(trid, next_serial(c), handle, url_encode(newname)));
end);

ns.ADD = need_auth(function (c, a)
	local trid, list, handle, name = a[1], a[2], a[3], a[4];
	local j = handle_to_jid(handle);
	if not j then send_error(c, 201, trid); return; end
	if j == c.jid then send_error(c, 201, trid); return; end
	c.lists = c.lists or compute_lists(c);
	if list ~= "FL" and list ~= "AL" and list ~= "BL" then send_error(c, 201, trid); return; end
	if c.lists[list][j] then send_error(c, 215, trid); return; end
	local nick = name and url_decode(name) or j;
	c.lists[list][j] = true;
	c.busy = true;
	if list == "FL" then
		roster_set(c, j, nick ~= j and nick or nil);
		subscription(c, j, "subscribe");
	elseif list == "AL" then
		c.data.allow[j] = true;
		c.data.block[j] = nil;
		subscription(c, j, "subscribed");
	elseif list == "BL" then
		c.data.block[j] = true;
		c.data.allow[j] = nil;
		c.lists.AL[j] = nil;
		subscription(c, j, "unsubscribed");
	end
	c.busy = nil;
	send_line(c, ("ADD %s %s %d %s %s"):format(trid, list, next_serial(c), j, url_encode(nick)));
	if list == "FL" and c.state and c.state ~= "HDN" then
		local s = contact_state(c, j);
		if s then send_line(c, ("ILN %s %s %s %s"):format(trid, s, j, url_encode(contact_nick(c, j)))); end
	end
	sync_lists(c);
end);

ns.REM = need_auth(function (c, a)
	local trid, list, handle = a[1], a[2], a[3];
	local j = handle_to_jid(handle);
	c.lists = c.lists or compute_lists(c);
	if not j or not c.lists[list] or list == "RL" then send_error(c, 201, trid); return; end
	if not c.lists[list][j] then send_error(c, 216, trid); return; end
	c.lists[list][j] = nil;
	c.busy = true;
	if list == "FL" then
		subscription(c, j, "unsubscribe");
		maybe_drop_item(c, j);
	elseif list == "AL" then
		c.data.allow[j] = nil;
		subscription(c, j, "unsubscribed");
		maybe_drop_item(c, j);
	elseif list == "BL" then
		c.data.block[j] = nil;
	end
	c.busy = nil;
	send_line(c, ("REM %s %s %d %s"):format(trid, list, next_serial(c), j));
	sync_lists(c);
end);

ns.XFR = need_auth(function (c, a)
	if a[2] ~= "SB" then send_error(c, 201, a[1]); return; end
	local cookie = new_cookie();
	cookies[cookie] = { ns = c, kind = "xfr", created = os.time() };
	timer.add_task(RING_TIMEOUT, function () cookies[cookie] = nil; end);
	send_line(c, ("XFR %s SB %s CKI %s"):format(a[1], c.sb_address, cookie));
end);

ns.SND = need_auth(function (c, a) send_line(c, ("SND %s %s"):format(a[1], a[2] or "")); end);
ns.FND = need_auth(function (c, a) send_line(c, ("FND %s 0 0"):format(a[1])); end);
ns.URL = need_auth(function (c, a) send_error(c, 710, a[1]); end);
function ns.PNG(c) send_line(c, "QNG"); end

function ns.OUT(c)
	send_line(c, "OUT");
	close_conn(c);
end

---------------------------------------------------------------------------
-- Switchboard

local sb = {};

local function sb_nick(c) return c.ns.data.nick or c.ns.user; end

local function sb_attach(c, ns_c)
	c.kind = "sb";
	c.ns = ns_c;
	c.participants = c.participants or {};
	c.count = c.count or 0;
	c.queue = c.queue or {};
	c.conn_state = "ready";
	ns_c.sbs[c] = true;
end

function sb.USR(c, a)
	local trid, handle, cookie = a[1], a[2], a[3];
	local ck = cookie and cookies[cookie];
	if not ck or ck.kind ~= "xfr" or ck.ns.closed or handle_to_jid(handle) ~= ck.ns.jid then
		send_error(c, 911, trid); close_conn(c); return;
	end
	cookies[cookie] = nil;
	c.sessid = new_sessid();
	sb_attach(c, ck.ns);
	send_line(c, ("USR %s OK %s %s"):format(trid, ck.ns.jid, url_encode(sb_nick(c))));
end

function sb.ANS(c, a)
	local trid, handle, cookie, sessid = a[1], a[2], a[3], a[4];
	local ck = cookie and cookies[cookie];
	if not ck or ck.kind ~= "rng" or ck.ns.closed or handle_to_jid(handle) ~= ck.ns.jid or ck.sb.sessid ~= sessid then
		send_error(c, 911, trid); close_conn(c); return;
	end
	cookies[cookie] = nil;
	local pending = ck.sb;
	ck.ns.sbs[pending] = nil;
	c.participants, c.count, c.queue, c.sessid = pending.participants, pending.count, pending.queue, pending.sessid;
	sb_attach(c, ck.ns);
	local i = 0;
	for _, j in ipairs(sorted_keys(c.participants)) do
		i = i + 1;
		send_line(c, ("IRO %s %d %d %s %s"):format(trid, i, c.count, j, url_encode(contact_nick(c.ns, j))));
	end
	send_line(c, ("ANS %s OK"):format(trid));
	local queue = c.queue;
	c.queue = {};
	for _, m in ipairs(queue) do send_msg(c, m[1], contact_nick(c.ns, m[1]), m[2]); end
end

local function sb_ready(handler)
	return function (c, a)
		if c.conn_state ~= "ready" then send_error(c, 302, a[1]); return; end
		return handler(c, a);
	end
end

sb.CAL = sb_ready(function (c, a)
	local trid, handle = a[1], a[2];
	local j = handle_to_jid(handle);
	if not j or j == c.ns.jid then send_error(c, 201, trid); return; end
	if c.participants[j] then send_error(c, 215, trid); return; end
	c.participants[j] = true;
	c.count = c.count + 1;
	send_line(c, ("CAL %s RINGING %s"):format(trid, c.sessid));
	-- XMPP kennt kein "Annehmen": der Kontakt ist sofort dabei
	send_line(c, ("JOI %s %s"):format(j, url_encode(contact_nick(c.ns, j))));
end);

local function parse_mime(payload)
	local head, body = payload:match("^(.-)\r\n\r\n(.*)$");
	if not head then head, body = payload, ""; end
	local headers = {};
	for line in (head .. "\r\n"):gmatch("(.-)\r\n") do
		local k, v = line:match("^([^:]+):%s*(.*)$");
		if k then headers[k:lower()] = v; end
	end
	return headers, body;
end

function sb.MSG(c, a, payload)
	local trid, ack = a[1], a[2];
	if c.conn_state ~= "ready" or c.ns.closed then send_error(c, 302, trid); return; end
	local headers, body = parse_mime(payload);
	local ctype = (headers["content-type"] or "text/plain"):lower();
	local delivered = false;
	if ctype:match("^text/plain") then
		body = body:gsub("\r\n", "\n");
		for j in pairs(c.participants) do
			local m = st.message({ to = j, type = "chat", id = id.medium() })
				:text_tag("body", body)
				:tag("active", { xmlns = xmlns_chatstates }):up();
			xmpp(c.ns, m);
			delivered = true;
		end
	elseif ctype:match("^text/x%-msmsgscontrol") then
		for j in pairs(c.participants) do
			xmpp(c.ns, st.message({ to = j, type = "chat" })
				:tag("composing", { xmlns = xmlns_chatstates }):up()
				:tag("no-store", { xmlns = xmlns_hints }):up());
		end
		delivered = true;
	else
		-- Einladungen (Dateiübertragung, NetMeeting ...) gibt es in XMPP so nicht
		delivered = false;
	end
	if ack == "A" then
		send_line(c, (delivered and "ACK %s" or "NAK %s"):format(trid));
	elseif ack == "N" and not delivered then
		send_line(c, ("NAK %s"):format(trid));
	end
end

function sb.OUT(c)
	close_conn(c);
end

---------------------------------------------------------------------------
-- Verbindungen

local function dispatch(c, a, payload)
	local cmd = table.remove(a, 1);
	if not c.kind then
		-- Erste Zeile entscheidet: Switchboard ("USR trid handle cookie",
		-- "ANS ...") oder Notification Server
		if cmd == "ANS" or (cmd == "USR" and a[2] ~= "MD5" and a[2] ~= "CTP" and #a == 3) then
			c.kind = "sb-unauthed";
		else
			c.kind = "ns";
			c.sbs = {};
			c.presence = {};
			c.nicks = {};
		end
	end
	local handlers = c.kind == "ns" and ns or sb;
	local h = handlers[cmd];
	if not h then
		module:log("debug", "MSNP: unbekannter Befehl %s", cmd);
		send_error(c, 200, a[1]);
		return;
	end
	h(c, a, payload);
end

local listener = {};

function listener.onconnect(conn)
	local c = { conn = conn, buf = "" };
	-- Adresse für Switchboard-Verweise: dieselbe, über die der Client kam
	local addr = sb_address_opt;
	if not addr then
		local sock = conn.socket and conn:socket();
		local name = conn.sockname or (sock and sock.getsockname and sock:getsockname());
		addr = name or "127.0.0.1";
		if addr:find(":", 1, true) then addr = "[" .. addr .. "]"; end
	end
	local port = conn.serverport and conn:serverport() or 1863;
	c.sb_address = addr:find(":%d+$") and addr or (addr .. ":" .. tostring(port));
	conns[conn] = c;
end

function listener.onincoming(conn, data)
	local c = conns[conn];
	if not c or c.closed then return; end
	c.buf = c.buf .. data;
	while not c.closed do
		if c.need then
			if #c.buf < c.need then break; end
			local payload = c.buf:sub(1, c.need);
			c.buf = c.buf:sub(c.need + 1);
			local a = c.pending;
			c.need, c.pending = nil, nil;
			local ok, err = pcall(dispatch, c, a, payload);
			if not ok then module:log("error", "MSNP-Fehler: %s", tostring(err)); end
		else
			local s, e = c.buf:find("\r?\n");
			if not s then
				if #c.buf > 4096 then close_conn(c); end
				break;
			end
			local line = c.buf:sub(1, s - 1);
			c.buf = c.buf:sub(e + 1);
			module:log("debug", "MSNP %s -> %s", c.kind or "?", line);
			local a = split(line);
			if #a > 0 then
				if a[1] == "MSG" then
					local len = tonumber(a[#a]);
					if not len or len < 0 or len > MAX_PAYLOAD then close_conn(c); break; end
					c.need, c.pending = len, a;
					table.remove(a); -- Länge
				else
					local ok, err = pcall(dispatch, c, a);
					if not ok then module:log("error", "MSNP-Fehler: %s", tostring(err)); end
				end
			end
		end
	end
end

function listener.ondisconnect(conn, err)
	local c = conns[conn];
	conns[conn] = nil;
	if not c then return; end
	c.closed = true;
	if c.kind == "ns" then
		for s in pairs(c.sbs or {}) do
			if s.conn and not s.closed then s.closed = true; s.conn:close(); end
			if s.cookie then cookies[s.cookie] = nil; end
		end
		if c.session and not c.session.destroyed then
			sm.destroy_session(c.session, err or "Verbindung getrennt");
		end
		if c.jid then module:log("info", "%s hat MSN Messenger beendet", c.jid); end
	elseif c.ns then
		c.ns.sbs[c] = nil;
	end
end

module:provides("net", {
	name = "msnp";
	listener = listener;
	default_port = 1863;
});

---------------------------------------------------------------------------
-- Hosts

function module.add_host(host_module)
	local host = host_module.host;
	msn_hosts[host] = true;
	host_module:log("info", "MSN Messenger-Anmeldung für %s aktiv", host);
	function host_module.unload()
		msn_hosts[host] = nil;
		for _, c in pairs(conns) do
			if c.host == host and c.kind == "ns" then
				send_line(c, "OUT SSD");
				close_conn(c);
			end
		end
	end
end
