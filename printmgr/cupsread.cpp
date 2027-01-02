// cupsread.cpp -- Drucker, Aufträge und Treiberoptionen über libcups lesen
#include "prncore.h"

#include <cups/cups.h>
#include <cups/ppd.h>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

// CUPS 3 streicht die PPD-Funktionen; Debian 13 liefert CUPS 2.4.
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"

#include "../common/remote/remote.h"

namespace prn {

// Anderer Server: dessen CUPS-Anschluss durch die SSH-Verbindung holen, so
// arbeitet libcups wie auf dem Server selbst.
static void route() {
	static std::string sock;
	if (!sock.empty() || !remote::active()) return;
	remote::Target t;
	std::string e, o;
	remote::parse(remote::state().target, t, e);
	sock = remote::socketDir() + "/cups-" + std::to_string(getpid());
	unlink(sock.c_str());
	remote::Args a = remote::sshArgs(t);
	a.insert(a.end(), { "-O", "forward", "-L", sock + ":/run/cups/cups.sock", "--", t.host });
	remote::run(a, o, NULL, true);
	cupsSetServer(sock.c_str());
	if (remote::run({ "id", "-un" }, o) == 0) cupsSetUser(o.substr(0, o.find('\n')).c_str());
	atexit([] {
		remote::Target t;
		std::string e, o;
		remote::parse(remote::state().target, t, e);
		remote::Args a = remote::sshArgs(t);
		a.insert(a.end(), { "-O", "cancel", "-L", sock + ":/run/cups/cups.sock", "--", t.host });
		remote::run(a, o, NULL, true);
		unlink(sock.c_str());
	});
}


bool printers(std::vector<Printer>& out, std::string& error) {
	out.clear();
	route();
	// Nicht cupsGetDests(): Das fragt auch Drucker anderer Rechner ab und
	// liest die persönlichen Vorgaben.
	http_t* h = httpConnect2(cupsServer(), ippPort(), NULL, AF_UNSPEC, cupsEncryption(), 1, 3000, NULL);
	if (!h) { error = "Der Druckdienst (CUPS) antwortet nicht."; return false; }
	std::string def;
	ipp_t* q = ippNewRequest(IPP_OP_CUPS_GET_DEFAULT);
	if (ipp_t* a = cupsDoRequest(h, q, "/")) { if (ipp_attribute_t* n = ippFindAttribute(a, "printer-name", IPP_TAG_NAME)) def = ippGetString(n, 0, NULL); ippDelete(a); }
	q = ippNewRequest(IPP_OP_CUPS_GET_PRINTERS);
	// CUPS verschweigt Drucker, die der Anfragende nicht benutzen darf. Hier
	// wird verwaltet, also sollen alle erscheinen.
	ippAddString(q, IPP_TAG_OPERATION, IPP_TAG_NAME, "requesting-user-name", NULL, "root");
	ipp_t* a = cupsDoRequest(h, q, "/");
	const bool ok = a && (ippGetStatusCode(a) <= IPP_STATUS_OK_CONFLICTING || ippGetStatusCode(a) == IPP_STATUS_ERROR_NOT_FOUND);
	if (!ok) error = cupsLastErrorString();
	Printer p;
	std::string message;
	auto flush = [&] { if (!p.name.empty()) { if (p.state != 3 && reasonText(p.reasons).empty()) p.reasons = reasonOf(message); message.clear(); p.standard = p.name == def; out.push_back(p); } p = Printer(); };
	if (ok) for (ipp_attribute_t* t = ippFirstAttribute(a); t; t = ippNextAttribute(a)) {
		const char* n = ippGetName(t);
		if (!n) { flush(); continue; }        // Trenner zwischen zwei Druckern
		auto s = [&] { const char* v = ippGetString(t, 0, NULL); return std::string(v ? v : ""); };
		if (!strcmp(n, "printer-name")) p.name = s();
		else if (!strcmp(n, "printer-info")) p.comment = s();
		else if (!strcmp(n, "printer-location")) p.location = s();
		else if (!strcmp(n, "printer-make-and-model")) p.model = s();
		else if (!strcmp(n, "device-uri")) p.uri = s();
		else if (!strcmp(n, "printer-state")) p.state = ippGetInteger(t, 0);
		else if (!strcmp(n, "printer-is-accepting-jobs")) p.accepting = ippGetBoolean(t, 0);
		else if (!strcmp(n, "printer-is-shared")) p.ipp = ippGetBoolean(t, 0);
		else if (!strcmp(n, "queued-job-count")) p.jobs = ippGetInteger(t, 0);
		else if (!strcmp(n, "printer-state-message")) message = s();
		else if (!strcmp(n, "printer-state-reasons")) for (int i = 0; i < ippGetCount(t); i++) p.reasons += std::string(i ? "," : "") + ippGetString(t, i, NULL);
	}
	flush();
	if (a) ippDelete(a);
	httpClose(h);
	return ok;
}

bool extra(const std::string& printer, Extra& x) {
	static const char* const A[] = { "requesting-user-name-allowed", "requesting-user-name-denied", "job-sheets-default", "printer-error-policy" };
	char uri[1024];
	httpAssembleURIf(HTTP_URI_CODING_ALL, uri, sizeof uri, "ipp", NULL, "localhost", 0, "/printers/%s", printer.c_str());
	ipp_t* q = ippNewRequest(IPP_OP_GET_PRINTER_ATTRIBUTES);
	ippAddString(q, IPP_TAG_OPERATION, IPP_TAG_URI, "printer-uri", NULL, uri);
	ippAddStrings(q, IPP_TAG_OPERATION, IPP_TAG_KEYWORD, "requested-attributes", 4, NULL, A);
	ipp_t* a = cupsDoRequest(CUPS_HTTP_DEFAULT, q, "/");
	const bool ok = a && ippGetStatusCode(a) <= IPP_STATUS_OK_CONFLICTING;
	auto all = [&](const char* n) {
		Strings v;
		ipp_attribute_t* t = ippFindAttribute(a, n, IPP_TAG_ZERO);
		for (int i = 0; t && i < ippGetCount(t); i++) if (const char* s = ippGetString(t, i, NULL)) v.push_back(s);
		return v;
	};
	if (ok) {
		x.allow = all(A[0]);
		x.deny = all(A[1]);
		const Strings b = all(A[2]), e = all(A[3]);
		if (b.size() > 0) x.startBanner = b[0];
		if (b.size() > 1) x.endBanner = b[1];
		if (!e.empty()) x.errorPolicy = e[0];
	}
	if (a) ippDelete(a);
	return ok;
}

std::vector<Job> jobs(const std::string& printer) {
	std::vector<Job> r;
	cups_job_t* v = NULL;
	const int n = cupsGetJobs2(CUPS_HTTP_DEFAULT, &v, printer.c_str(), 0, CUPS_WHICHJOBS_ACTIVE);
	for (int i = 0; i < n; i++) {
		Job j;
		j.id = v[i].id; j.state = v[i].state; j.priority = v[i].priority; j.kbytes = v[i].size; j.created = v[i].creation_time;
		j.title = v[i].title ? v[i].title : ""; j.user = v[i].user ? v[i].user : ""; j.format = v[i].format ? v[i].format : "";
		r.push_back(j);
	}
	if (n > 0) cupsFreeJobs(n, v);
	return r;
}

// Beschriftungen, die in fast jeder PPD nur englisch vorkommen
static std::string german(const std::string& key, const std::string& text) {
	static const char* const T[][2] = {
		{ "PageSize", "Papierformat" }, { "InputSlot", "Papierquelle" }, { "MediaType", "Papierart" }, { "OutputBin", "Ausgabefach" }, { "Duplex", "Beidseitiger Druck" },
		{ "ColorModel", "Farbe" }, { "Resolution", "Auflösung" }, { "Collate", "Sortieren" }, { "cupsPrintQuality", "Druckqualität" }, { "PrintoutMode", "Druckqualität" },
	};
	for (auto& t : T) if (key == t[0]) return t[1];
	return text;
}
static std::string germanValue(const std::string& key, const std::string& value, const std::string& text) {
	static const char* const T[][3] = {
		{ "Duplex", "None", "Aus" }, { "Duplex", "DuplexNoTumble", "Lange Seite (Hochformat)" }, { "Duplex", "DuplexTumble", "Kurze Seite (Querformat)" },
		{ "ColorModel", "Gray", "Graustufen" }, { "ColorModel", "RGB", "Farbe" }, { "cupsPrintQuality", "Draft", "Entwurf" }, { "cupsPrintQuality", "Normal", "Normal" }, { "cupsPrintQuality", "High", "Hoch" },
		{ "", "True", "Ja" }, { "", "False", "Nein" }, { "InputSlot", "Auto", "Automatisch" }, { "InputSlot", "Manual", "Manuelle Zufuhr" },
	};
	for (auto& t : T) if ((!*t[0] || key == t[0]) && value == t[1]) return t[2];
	return text;
}

std::vector<Option> options(const std::string& printer) {
	std::vector<Option> r;
	const char* file = cupsGetPPD(printer.c_str());
	if (!file) return r;
	const std::string name = file;
	ppd_file_t* ppd = ppdOpenFile(name.c_str());
	if (ppd) {
		ppdLocalize(ppd);
		ppdMarkDefaults(ppd);
		for (int g = 0; g < ppd->num_groups; g++) for (int i = 0; i < ppd->groups[g].num_options; i++) {
			const ppd_option_t& o = ppd->groups[g].options[i];
			if (!strcmp(o.keyword, "PageRegion")) continue;
			Option x;
			x.key = o.keyword;
			x.text = german(o.keyword, o.text);
			x.group = ppd->groups[g].text;
			x.installable = strstr(ppd->groups[g].name, "Installable") != NULL;
			x.value = o.defchoice;
			for (int c = 0; c < o.num_choices; c++) x.choices.push_back({ o.choices[c].choice, germanValue(o.keyword, o.choices[c].choice, o.choices[c].text) });
			r.push_back(x);
		}
		ppdClose(ppd);
	}
	unlink(name.c_str());
	return r;
}

} // namespace prn
