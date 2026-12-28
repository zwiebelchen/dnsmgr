// spicelink.cpp -- siehe spicelink.h
#include "spicelink.h"

#include <algorithm>
#include <spice-client.h>
#include <unistd.h>

struct SpiceLink::Impl {
	SpiceLink* q = NULL;
	std::function<int()> connect;
	SpiceSession* session = NULL;
	SpiceMainChannel* main = NULL;
	SpiceInputsChannel* inputs = NULL;
	SpiceChannel* display = NULL;
	bool ended = false, sound = false;
	std::string error;
	// Bildspeicher des Kanals
	const uint8_t* src = NULL;
	int format = 0, w = 0, h = 0, stride = 0;
	uint32_t* dst = NULL;
	int buttons = 0, x = -1, y = -1;

	void copy(int x0, int y0, int cw, int ch) {
		if (!src || !dst) return;
		const int x1 = std::min(w, x0 + cw), y1 = std::min(h, y0 + ch);
		x0 = std::max(0, x0); y0 = std::max(0, y0);
		for (int r = y0; r < y1; r++) {
			const uint8_t* line = src + (ptrdiff_t)r * stride;
			uint32_t* o = dst + (size_t)r * w;
			if (format == SPICE_SURFACE_FMT_16_565 || format == SPICE_SURFACE_FMT_16_555) {
				const uint16_t* p = (const uint16_t*)line;
				const bool six = format == SPICE_SURFACE_FMT_16_565;
				for (int c = x0; c < x1; c++) {
					const uint32_t v = p[c], R = six ? v >> 11 : (v >> 10) & 31, G = six ? (v >> 5) & 63 : ((v >> 5) & 31) << 1, B = v & 31;
					o[c] = 0xff000000u | (B * 255 / 31) << 16 | (G * 255 / 63) << 8 | R * 255 / 31;
				}
			} else {
				const uint32_t* p = (const uint32_t*)line;
				for (int c = x0; c < x1; c++) { const uint32_t v = p[c]; o[c] = 0xff000000u | (v & 0xff) << 16 | (v & 0xff00) | ((v >> 16) & 0xff); }
			}
		}
	}

	static void onCreate(SpiceChannel*, gint format, gint w, gint h, gint stride, gint, gpointer data, gpointer u) {
		Impl* d = (Impl*)u;
		d->src = NULL;
		if (w < 1 || h < 1 || w > 8192 || h > 8192) return;
		d->format = format; d->w = w; d->h = h; d->stride = stride; d->src = (const uint8_t*)data;
		d->dst = d->q->resize ? d->q->resize(w, h) : NULL;
		d->copy(0, 0, w, h);
		if (d->q->changed) d->q->changed();
	}
	static void onDestroy(SpiceChannel*, gpointer u) { ((Impl*)u)->src = NULL; }
	static void onInvalidate(SpiceChannel*, gint x, gint y, gint w, gint h, gpointer u) {
		Impl* d = (Impl*)u;
		d->copy(x, y, w, h);
		if (d->q->changed) d->q->changed();
	}
	static void onFd(SpiceChannel* c, gint, gpointer u) {
		const int fd = ((Impl*)u)->connect();
		if (fd < 0 || !spice_channel_open_fd(c, fd)) { if (fd >= 0) ::close(fd); ((Impl*)u)->ended = true; }
	}
	static void onEvent(SpiceChannel* c, SpiceChannelEvent e, gpointer u) {
		Impl* d = (Impl*)u;
		switch (e) {
		case SPICE_CHANNEL_OPENED: case SPICE_CHANNEL_SWITCHING: case SPICE_CHANNEL_NONE: return;
		case SPICE_CHANNEL_ERROR_AUTH: d->error = "Das Kennwort für den Bildschirm wurde abgelehnt."; break;
		case SPICE_CHANNEL_CLOSED: break;
		default: if (d->error.empty()) d->error = "Die SPICE-Verbindung mit dem virtuellen Computer ist fehlgeschlagen."; break;
		}
		// Fällt nur der Ton aus, bleibt das Bild
		if (SPICE_IS_MAIN_CHANNEL(c) || SPICE_IS_DISPLAY_CHANNEL(c) || SPICE_IS_INPUTS_CHANNEL(c)) d->ended = true;
	}
	static void onChannel(SpiceSession*, SpiceChannel* c, gpointer u) {
		Impl* d = (Impl*)u;
		int id = 0;
		g_object_get(c, "channel-id", &id, NULL);
		g_signal_connect(c, "open-fd", G_CALLBACK(onFd), u);
		g_signal_connect(c, "channel-event", G_CALLBACK(onEvent), u);
		if (SPICE_IS_MAIN_CHANNEL(c)) d->main = SPICE_MAIN_CHANNEL(c);
		else if (SPICE_IS_INPUTS_CHANNEL(c)) { d->inputs = SPICE_INPUTS_CHANNEL(c); spice_channel_connect(c); }
		else if (SPICE_IS_DISPLAY_CHANNEL(c) && id == 0) {
			d->display = c;
			g_signal_connect(c, "display-primary-create", G_CALLBACK(onCreate), u);
			g_signal_connect(c, "display-primary-destroy", G_CALLBACK(onDestroy), u);
			g_signal_connect(c, "display-invalidate", G_CALLBACK(onInvalidate), u);
			spice_channel_connect(c);
		} else if (SPICE_IS_PLAYBACK_CHANNEL(c)) d->sound = true;      // verbindet SpiceAudio
	}
	static void onGone(SpiceSession*, SpiceChannel* c, gpointer u) {
		Impl* d = (Impl*)u;
		g_signal_handlers_disconnect_by_data(c, u);
		if ((SpiceChannel*)d->main == c) d->main = NULL;
		if ((SpiceChannel*)d->inputs == c) d->inputs = NULL;
		if (d->display == c) { d->display = NULL; d->src = NULL; }
	}
	int mask() const { return (buttons & 1 ? SPICE_MOUSE_BUTTON_MASK_LEFT : 0) | (buttons & 2 ? SPICE_MOUSE_BUTTON_MASK_MIDDLE : 0) | (buttons & 4 ? SPICE_MOUSE_BUTTON_MASK_RIGHT : 0); }
	void move(int nx, int ny) {
		int mode = SPICE_MOUSE_MODE_CLIENT;
		if (main) g_object_get(main, "mouse-mode", &mode, NULL);
		if (mode == SPICE_MOUSE_MODE_CLIENT) spice_inputs_channel_position(inputs, nx, ny, 0, mask());
		else if (x >= 0) spice_inputs_channel_motion(inputs, nx - x, ny - y, mask());
		x = nx; y = ny;
	}
};

SpiceLink::SpiceLink(std::function<int()> connect, const std::string& password) : d(new Impl) {
	d->q = this;
	d->connect = connect;
	d->session = spice_session_new();
	g_object_set(d->session, "password", password.c_str(), "enable-usbredir", FALSE, "enable-smartcard", FALSE, "enable-audio", TRUE, NULL);
	g_signal_connect(d->session, "channel-new", G_CALLBACK(Impl::onChannel), d);
	g_signal_connect(d->session, "channel-destroy", G_CALLBACK(Impl::onGone), d);
	spice_audio_get(d->session, NULL);
	if (!spice_session_open_fd(d->session, -1)) d->ended = true;
}
SpiceLink::~SpiceLink() {
	resize = nullptr;
	changed = nullptr;
	g_signal_handlers_disconnect_by_data(d->session, d);
	for (GList *l = spice_session_get_channels(d->session), *i = l; i; i = i->next) { g_signal_handlers_disconnect_by_data(i->data, d); if (!i->next) g_list_free(l); }
	spice_session_disconnect(d->session);
	g_object_unref(d->session);
	pump();
	delete d;
}
void SpiceLink::pump() { for (int i = 0; i < 200 && g_main_context_pending(NULL); i++) g_main_context_iteration(NULL, FALSE); }
bool SpiceLink::ended() const { return d->ended; }
std::string SpiceLink::error() const { return d->error; }
bool SpiceLink::sound() const { return d->sound; }
void SpiceLink::pointer(int x, int y, int b) {
	if (!d->inputs) return;
	const int change = b ^ d->buttons;
	d->move(x, y);
	static const int B[] = { SPICE_MOUSE_BUTTON_LEFT, SPICE_MOUSE_BUTTON_MIDDLE, SPICE_MOUSE_BUTTON_RIGHT };
	for (int i = 0; i < 3; i++) if (change & (1 << i)) {
		d->buttons ^= 1 << i;
		if (b & (1 << i)) spice_inputs_channel_button_press(d->inputs, B[i], d->mask()); else spice_inputs_channel_button_release(d->inputs, B[i], d->mask());
	}
}
void SpiceLink::wheel(int x, int y, bool up) {
	if (!d->inputs) return;
	d->move(x, y);
	const int b = up ? SPICE_MOUSE_BUTTON_UP : SPICE_MOUSE_BUTTON_DOWN;
	spice_inputs_channel_button_press(d->inputs, b, d->mask());
	spice_inputs_channel_button_release(d->inputs, b, d->mask());
}
void SpiceLink::key(unsigned c, bool press) {
	if (!d->inputs || !c) return;
	if (press) spice_inputs_channel_key_press(d->inputs, c); else spice_inputs_channel_key_release(d->inputs, c);
}
