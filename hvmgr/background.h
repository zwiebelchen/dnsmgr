// background.h -- eine Abfrage im Hintergrund, ohne dass das Fenster stehen bleibt
//
// Über SSH dauert schon "Welche Computer gibt es?" eine Sekunde und mehr.
// Der Auftrag läuft in einem eigenen Thread und darf FOX nicht anfassen; danach
// meldet sich die Pipe im Fenster (SEL_IO_READ), das finish() aufruft.
// Ergebnisse gehören in einen shared_ptr, den beide Funktionen festhalten.
#pragma once

#include <atomic>
#include <fcntl.h>
#include <functional>
#include <fx.h>
#include <thread>
#include <unistd.h>

class Background {
	FXApp* app;
	int fd[2] = { -1, -1 };
	std::thread worker;
	std::atomic<bool> ended{true};
	std::function<void()> then;
public:
	Background(FXApp* a, FXObject* owner, FXSelector id) : app(a) {
		if (pipe2(fd, O_CLOEXEC | O_NONBLOCK) != 0) { fd[0] = fd[1] = -1; return; }
		app->addInput(fd[0], INPUT_READ, owner, id);
	}
	~Background() {
		if (fd[0] >= 0) app->removeInput(fd[0], INPUT_READ);
		// Das Fenster ist schon zu; auf einen toten Server nicht ewig warten
		for (int i = 0; i < 150 && !ended; i++) usleep(20000);
		if (!ended) _exit(0);
		if (worker.joinable()) worker.join();
		if (fd[0] >= 0) { close(fd[0]); close(fd[1]); }
	}
	bool busy() const { return worker.joinable(); }
	void start(std::function<void()> job, std::function<void()> done) {
		if (busy()) return;
		then = done;
		ended = false;
		worker = std::thread([this, job] { job(); ended = true; const char c = 1; if (fd[1] < 0 || write(fd[1], &c, 1) != 1) return; });
	}
	void finish() {
		char c;
		if (read(fd[0], &c, 1) != 1 || !busy()) return;
		worker.join();
		std::function<void()> f;
		f.swap(then);
		if (f) f();
	}
};
