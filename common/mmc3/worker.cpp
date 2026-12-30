// worker.cpp -- siehe worker.h
#include "worker.h"
#include "../remote/remote.h"
#include <boost/json/src.hpp>
#include <sys/stat.h>

namespace worker {

static std::string locate(const Where& w) {
	for (const char* p : { "/usr/lib/ice2k/", "/usr/local/lib/ice2k/" }) if (remote::exists(p + w.tool + "/" + w.script)) return p + w.tool + "/" + w.script;
	return "";
}
// Mit Root-Rechten nur starten, was allein root ändern kann: die Datei, alles
// im selben Ordner und die Ordner darüber.
static bool trusted(const std::string& path) {
	auto fine = [](const std::string& p) { struct stat s; return stat(p.c_str(), &s) == 0 && s.st_uid == 0 && !(s.st_mode & 022); };
	std::string d = path.substr(0, path.rfind('/'));
	std::vector<remote::Entry> all;
	if (!remote::list(d, all)) return false;
	for (auto& e : all) if (!fine(d + "/" + e.name)) return false;
	for (; !d.empty(); d.erase(d.rfind('/'))) if (!fine(d)) return false;
	return fine("/");
}

Reply run(const Where& w, const json::value& request) {
	Reply r;
	const std::string path = locate(w);
	if (path.empty()) {
		r.error = "Das Paket " + w.package + " ist auf " + (remote::active() ? remote::name() : "diesem Computer") + " nicht installiert.";
		return r;
	}
	if (w.root && !remote::active() && !trusted(path)) {
		r.error = "Die Hilfsprogramme unter " + path.substr(0, path.rfind('/')) + " dürfen nur root gehören und nur von root geändert werden können. Installieren Sie das Paket " + w.package + " neu.";
		return r;
	}
	remote::Args a = { "/usr/bin/python3", w.flags, path };
	if (w.root && (remote::active() || geteuid() != 0)) a.insert(a.begin(), "i2ksudo");
	std::string out, err;
	const std::string in = json::serialize(request);
	const int rc = remote::run(a, out, &err, false, &in);
	boost::system::error_code ec;
	const json::value v = json::parse(out, ec);
	if (ec || !v.is_object()) {
		if (err.size() > 600) err = err.substr(err.size() - 600);
		r.error = rc == 126 || rc == 127 || rc == 1 ? "Der Vorgang wurde nicht ausgeführt. Es fehlen Root-Rechte, oder die Anmeldung wurde abgebrochen." : "Das Hilfsprogramm hat nicht verständlich geantwortet.";
		if (!err.empty()) r.error += "\n\n" + err;
		return r;
	}
	r.ok = yes(v, "ok");
	r.v = get(v, w.key.c_str());
	r.error = str(v, "error");
	if (!r.ok && r.error.empty()) r.error = "Der Vorgang ist fehlgeschlagen.";
	return r;
}

Reply call(FXWindow* owner, const std::string& busy, const Where& w, const std::string& action, const json::object& data, const std::string& title) {
	Reply r;
	json::object q;
	q["action"] = action;
	q["data"] = data;
	mmc3::work(owner, busy, [&] { r = run(w, q); });
	if (!r.ok && !title.empty()) mmc3::fail(owner, title, r.error);
	return r;
}

const json::value& get(const json::value& v, const char* key) {
	static const json::value none;
	if (!v.is_object()) return none;
	const json::value* p = v.get_object().if_contains(key);
	return p ? *p : none;
}
std::string str(const json::value& v) {
	switch (v.kind()) {
	case json::kind::null: return "";
	case json::kind::bool_: return v.get_bool() ? "Ja" : "Nein";
	case json::kind::string: return std::string(v.get_string().c_str(), v.get_string().size());
	case json::kind::double_: { char b[32]; snprintf(b, sizeof b, "%g", v.get_double()); return b; }
	default: return json::serialize(v);
	}
}
std::string str(const json::value& v, const char* key) { return str(get(v, key)); }
bool yes(const json::value& v, const char* key) { const json::value& x = get(v, key); return x.is_bool() && x.get_bool(); }
const json::array& arr(const json::value& v, const char* key) {
	static const json::array none;
	const json::value& x = get(v, key);
	return x.is_array() ? x.get_array() : none;
}
std::string joined(const json::value& v, const char* key, const char* sep) {
	std::string o;
	for (auto& x : arr(v, key)) o += (o.empty() ? "" : sep) + str(x);
	return o;
}
json::object object(const mmc3::Values& v) { json::object o; for (auto& x : v) o[x.first] = x.second; return o; }
std::string pretty(const json::value& v, int d) {
	const std::string pad(d * 2, ' ');
	std::string o;
	if (v.is_object()) {
		for (auto& x : v.get_object()) {
			const bool deep = x.value().is_object() || (x.value().is_array() && !x.value().get_array().empty() && !x.value().get_array()[0].is_primitive());
			o += pad + std::string(x.key()) + ":" + (deep ? "\n" + pretty(x.value(), d + 1) : " " + pretty(x.value(), 0) + "\n");
		}
	} else if (v.is_array()) {
		const bool flat = v.get_array().empty() || v.get_array()[0].is_primitive();
		if (flat) { for (auto& x : v.get_array()) o += (o.empty() ? "" : ", ") + str(x); }
		else for (auto& x : v.get_array()) o += pretty(x, d) + "\n";
	} else o = str(v);
	return o;
}

} // namespace worker
