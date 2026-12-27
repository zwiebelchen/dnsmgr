// certdlg.h -- Serverzertifikat und Schlüssel auswählen; prüft, ob beide
// zusammengehören. Braucht common/sysrun.
#pragma once

#include "dlg.h"
#include "../sysrun/sysrun.h"

namespace ice2kui {

inline bool certDialog(FXWindow* owner, std::string& cert, std::string& key) {
	Dlg dlg(owner, "Serverzertifikat");
	FXTextField *c, *k;
	dlg.okCancel([&] {
		const std::string cc = trimmed(c->getText()), kk = trimmed(k->getText());
		if (!cc.empty()) {
			std::string out;
			// Schlüssel und Zertifikat müssen zusammengehören
			const char* const test = "a=$(openssl x509 -noout -pubkey -in \"$1\") || exit 1; b=$(openssl pkey -pubout -in \"${2:-$1}\" -passin pass:) || exit 2; [ \"$a\" = \"$b\" ] || exit 3";
			const int rc = sysrun::run({ "sh", "-c", test, "sh", cc, kk }, out, true);
			if (rc != 0) return dlg.fail(rc == 1 ? "Das Zertifikat kann nicht gelesen werden." : rc == 2 ? "Der private Schlüssel kann nicht gelesen werden oder ist mit einem\nKennwort geschützt." : rc == 3 ? "Zertifikat und privater Schlüssel gehören nicht zusammen." : "Die Dateien konnten nicht geprüft werden.");
		}
		cert = cc;
		key = kk;
		return true;
	});
	text(&dlg, "Das Zertifikat stellt zum Beispiel die Zertifizierungsstelle dieses Servers aus\n(\"Zertifizierungsstelle\" unter Verwaltung). Beide Dateien im Format PEM.");
	FXMatrix* m = new FXMatrix(&dlg, 3, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 6,6);
	auto line = [&](const char* t, const std::string& v) {
		label(m, t);
		FXTextField* f = new FXTextField(m, 44, NULL, 0, FIELD);
		f->setText(fx(v));
		dlg.button(m, "...", [&dlg, f] { const FXString n = FXFileDialog::getOpenFilename(&dlg, "Datei wählen", f->getText().empty() ? FXString("/etc/ssl/") : f->getText()); if (!n.empty()) f->setText(n); });
		return f;
	};
	c = line("&Zertifikat:", cert);
	k = line("&Privater Schlüssel:", key);
	dlg.focus(c);
	return dlg.execute(PLACEMENT_OWNER);
}

} // namespace ice2kui
