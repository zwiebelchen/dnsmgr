// ask.h -- kleine Abfrage eines Namens. FXInputDialog hat englische
// Schaltflächen und passt nicht zum Rest.
#pragma once

#include <fx.h>

namespace mmc {

// true, wenn mit OK ein nicht leerer Text bestätigt wurde. Ein unveränderter
// zählt nur mit keep, wenn die Vorgabe also ein brauchbarer Vorschlag ist.
inline bool askText(FXWindow* owner, const FXString& title, const FXString& label, FXString& value, bool keep = false) {
	FXDialogBox dlg(owner, title, DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,0,0, 12,12,12,12, 0,6);
	FXHorizontalFrame* b = new FXHorizontalFrame(&dlg, LAYOUT_SIDE_BOTTOM | LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,6,0, 6,0);
	new FXButton(b, "OK", NULL, &dlg, FXDialogBox::ID_ACCEPT, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	new FXButton(b, "Abbrechen", NULL, &dlg, FXDialogBox::ID_CANCEL, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	new FXLabel(&dlg, label, NULL, JUSTIFY_LEFT);
	FXTextField* f = new FXTextField(&dlg, 38, &dlg, FXDialogBox::ID_ACCEPT, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
	f->setText(value);
	dlg.create();
	f->setFocus();
	f->selectAll();
	if (!dlg.execute(PLACEMENT_OWNER)) return false;
	FXString neu = f->getText();
	neu.trim();
	if (neu.empty() || (neu == value && !keep)) return false;
	value = neu;
	return true;
}

} // namespace mmc
