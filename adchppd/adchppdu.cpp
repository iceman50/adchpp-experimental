/*
 * Copyright (C) 2006-2025 Jacek Sieka, arnetheduck on gmail point com
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.
 */

#include <adchpp/adchpp.h>
#include <adchpp/common.h>

#include <adchpp/Util.h>
#include <adchpp/version.h>
#include <adchpp/File.h>
#include <adchpp/Core.h>
#include <adchpp/SocketManager.h>
#include <adchpp/shared_ptr.h>

#include <asio/signal_set.hpp>
#include <signal.h>
#include <limits.h>
#include <locale.h>
#include <sys/stat.h>
#include <fcntl.h>
#ifdef __linux__
#include <sys/file.h>
#endif

#include "adchppd.h"

using namespace std;
using namespace adchpp;

static FILE* pidFile;
static string pidFileName;
static bool asdaemon = false;

static void uninit() {
	if(!asdaemon)
		printf("Shut down");

	if(pidFile != NULL)
		fclose(pidFile);
	pidFile = NULL;

	if(!pidFileName.empty())
		unlink(pidFileName.c_str());
}

static int daemonize() {
	// Keep the original process alive until listeners, plugins and the PID file
	// are ready. EOF without the ready byte means startup failed in a child.
	int status[2];
	if(pipe(status) < 0)
		throw Exception("Cannot create daemon startup pipe");
	switch(fork()) {
	case -1:
		throw Exception("First fork failed");
	case 0:
		close(status[0]);
		break;
	default: {
		close(status[1]);
		char ready;
		ssize_t count;
		do {
			count = read(status[0], &ready, 1);
		} while(count < 0 && errno == EINTR);
		close(status[0]);
		_exit(count == 1 && ready == 1 ? 0 : 1);
	}
	}

	if(setsid() < 0) throw Exception("setsid failed");

	switch(fork()) {
		case -1: throw Exception("Second fork failed");
		case 0: break;
		default: _exit(0);
	}

	if(chdir("/") < 0) throw Exception("Cannot change to /");
	const int nullFd = open("/dev/null", O_RDWR);
	if(nullFd < 0 || dup2(nullFd, STDIN_FILENO) < 0 || dup2(nullFd, STDOUT_FILENO) < 0)
		throw Exception("Cannot redirect daemon input and output");
	if(nullFd > STDERR_FILENO) close(nullFd);
	return status[1];
}

static void runHub(const string& configPath, int startupFd) {
	auto core = Core::create(configPath);
	// Register after daemonizing. Asio dispatches shutdown on the hub thread,
	// outside the POSIX signal handler, including during TLS handshakes.
	asio::signal_set signals(core->getSocketManager().getExecutor(), SIGINT, SIGTERM);
	signals.async_wait([&](const std::error_code& error, int) {
		if(!error) core->shutdown();
	});
	sigset_t stopSignals;
	sigemptyset(&stopSignals);
	sigaddset(&stopSignals, SIGINT);
	sigaddset(&stopSignals, SIGTERM);
	const int error = pthread_sigmask(SIG_UNBLOCK, &stopSignals, nullptr);
	if(error) throw Exception(strerror(error));

	prepareHub(*core);
	if(pidFile && (fprintf(pidFile, "%d\n", (int)getpid()) < 0 || fflush(pidFile) != 0))
		throw Exception("Failed to write PID file");
	if(startupFd >= 0) {
		// Retain stderr for diagnostics until startup has succeeded.
		if(dup2(STDOUT_FILENO, STDERR_FILENO) < 0)
			throw Exception("Cannot redirect daemon errors");
		const char ready = 1;
		ssize_t count;
		do {
			count = write(startupFd, &ready, 1);
		} while(count < 0 && errno == EINTR);
		close(startupFd);
		if(count != 1) throw Exception("Cannot report daemon startup");
	} else {
		printf("%s running, press ctrl-c to exit...\n", versionString.c_str());
	}
	core->run();
}

static void printUsage() {
	printf("Usage: adchppd [-c <configdir>] [-d] [-p <pid-file>] | [-v] | [-h]\n");
}

int main(int argc, char* argv[]) {
	setlocale(LC_ALL, "");

	char buf[PATH_MAX + 1] = { 0 };
	char* path = buf;
	if (readlink("/proc/self/exe", buf, sizeof (buf)) == -1) {
		path = getenv("_");
	}

	Util::setApp(path == NULL ? argv[0] : path);
	string configPath = "/etc/adchpp/";

	for(int i = 1; i < argc; i++) {
		if(strcmp(argv[i], "-d") == 0) {
			asdaemon = true;
		} else if(strcmp(argv[i], "-v") == 0) {
			printf("%s\n", versionString.c_str());
			return 0;
		} else if(strcmp(argv[i], "-c") == 0) {
			if((i + 1) == argc) {
				fprintf(stderr, "-c <directory>\n");
				return 1;
			}

			i++;
			string cfg = argv[i];
			if(cfg[0] != '/') {
				fprintf(stderr, "Config dir must be an absolute path\n");
				return 2;
			}

			if(cfg[cfg.length() - 1] != '/') {
				cfg+='/';
			}

			configPath = cfg;
		} else if(strcmp(argv[i], "-p") == 0) {
			if((i+1) == argc) {
				fprintf(stderr, "-p <pid-file>\n");
				return 1;
			}

			i++;
			pidFileName = argv[i];
		} else if(strcmp(argv[i], "-h") == 0) {
			printUsage();
			return 0;
		} else {
			fprintf(stderr, "Unknown parameter: %s\n", argv[i]);
			return 4;
		}
	}

	// Protect files created by the daemon and Lua, even without a service unit.
	umask(0077);
	signal(SIGPIPE, SIG_IGN);
	signal(SIGHUP, SIG_IGN);
	if(asdaemon) {
		// Do not let a lock, PID file or pipe occupy a closed standard descriptor.
		for(int fd = 0; fd <= STDERR_FILENO; ++fd) {
			if(fcntl(fd, F_GETFD) < 0 && errno == EBADF && open("/dev/null", O_RDWR) != fd)
				return 1;
		}
	}
#ifdef __linux__
	// Hold the same directory lock as the offline editor. This also covers
	// aliases of the path and prevents a second writer before PID creation.
	const int configLock = open(configPath.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if(configLock == -1 || flock(configLock, LOCK_EX | LOCK_NB) == -1) {
		fprintf(stderr, "Cannot lock configuration directory %s: %s\n", configPath.c_str(), strerror(errno));
		return 1;
	}
#endif
	if(!pidFileName.empty()) {
		pidFileName = File::makeAbsolutePath(configPath, pidFileName);
		pidFile = fopen(pidFileName.c_str(), "w");
		if(pidFile == NULL) {
			fprintf(stderr, "Can't open %s for writing\n", pidFileName.c_str());
			return 1;
		}
	}

	int result = 0;
	try {
		runHub(configPath, asdaemon ? daemonize() : -1);
	} catch(const std::exception& e) {
		fprintf(stderr, "FATAL: Can't run ADCH++: %s\n", e.what());
		result = 1;
	}
	uninit();
#ifdef __linux__
	close(configLock);
#endif
	return result;
}
