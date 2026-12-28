// run.h -- Befehl ohne Shell ausführen, Ausgabe und Rückgabewert liefern
#pragma once
#define BOOST_JSON_HEADER_ONLY 1
#include <boost/json/src.hpp>
#include <cstdio>
#include <fcntl.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace json = boost::json;

inline int runCommand(const std::vector<std::string>& args, std::string& out) {
	int p[2];
	if (args.empty() || pipe2(p, O_CLOEXEC)) return 127;
	const pid_t pid = fork();
	if (pid < 0) { close(p[0]); close(p[1]); return 127; }
	if (!pid) {
		const int null = open("/dev/null", O_RDONLY);
		dup2(null, 0); dup2(p[1], 1); dup2(p[1], 2);
		std::vector<char*> a;
		for (auto& s : args) a.push_back(const_cast<char*>(s.c_str()));
		a.push_back(NULL);
		execvp(a[0], a.data());
		_exit(127);
	}
	close(p[1]);
	char b[4096];
	for (ssize_t n; (n = read(p[0], b, sizeof(b))) > 0;) out.append(b, n);
	close(p[0]);
	int st = 0;
	waitpid(pid, &st, 0);
	return WIFEXITED(st) ? WEXITSTATUS(st) : 128;
}
inline int fail(const std::string& e) { fprintf(stderr, "%s\n", e.empty() ? "Unbekannter Fehler." : e.c_str()); return 1; }
inline int print(const json::value& v) { puts(json::serialize(v).c_str()); return 0; }
