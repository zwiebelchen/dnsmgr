// sysrun.cpp -- siehe sysrun.h
#include "sysrun.h"

#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>

namespace sysrun {

int run(Args args, std::string& out, bool root) {
	if (root) args.insert(args.begin(), "i2ksudo");
	std::vector<char*> argv;
	for (auto& a : args) argv.push_back(&a[0]);
	argv.push_back(NULL);
	int p[2];
	if (pipe(p) != 0) return -1;
	const pid_t pid = fork();
	if (pid == 0) {
		dup2(p[1], STDOUT_FILENO);
		dup2(p[1], STDERR_FILENO);
		close(p[0]);
		close(p[1]);
		execvp(argv[0], argv.data());
		_exit(127);
	}
	close(p[1]);
	if (pid < 0) { close(p[0]); return -1; }
	char buf[8192];
	for (ssize_t n; (n = read(p[0], buf, sizeof buf)) > 0; ) out.append(buf, n);
	close(p[0]);
	int st = 0;
	waitpid(pid, &st, 0);
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

void detach(const Args& args) {
	const pid_t pid = fork();
	if (pid == 0) {
		setsid();
		if (fork() == 0) {
			Args a = args;
			std::vector<char*> argv;
			for (auto& x : a) argv.push_back(&x[0]);
			argv.push_back(NULL);
			execvp(argv[0], argv.data());
			_exit(127);
		}
		_exit(0);
	}
	if (pid > 0) waitpid(pid, NULL, 0);
}

bool readFile(const std::string& path, std::string& out) {
	std::ifstream in(path, std::ios::binary);
	if (!in) return false;
	std::ostringstream s;
	s << in.rdbuf();
	out = s.str();
	return true;
}

std::string quote(const std::string& s) {
	std::string o = "'";
	for (char c : s) if (c == '\'') o += "'\\''"; else o += c;
	return o + "'";
}

} // namespace sysrun
