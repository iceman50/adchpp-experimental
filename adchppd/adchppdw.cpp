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

#include <adchpp/LogManager.h>
#include <adchpp/Util.h>
#include <adchpp/version.h>
#include <adchpp/File.h>
#include <adchpp/shared_ptr.h>

#include "adchppd.h"
#include "../windows/ConfigUse.h"

#include <locale.h>

using namespace adchpp;
using namespace std;

static const string modName = "adchpp";

#define LOGERROR(func) LOG(modName, func " failed: " + Util::translateError(GetLastError()))
#define PRINTERROR(func) fprintf(stderr, func " failed: code %lu: %s\n", GetLastError(), Util::translateError(GetLastError()).c_str())

bool asService = true;
static const TCHAR* serviceName = _T("adchppd-experimental");
static adchpp::shared_ptr<Core> core;
static string configPath;

static void installService() {
	SC_HANDLE scm = OpenSCManager(NULL, NULL, SC_MANAGER_CREATE_SERVICE);
	if(scm == NULL) {
		PRINTERROR("OpenSCManager");
		return;
	}

	string cmdLine = '"' + Util::getAppName() + "\" -c \"" + configPath + "\\\" -d \"" + string(serviceName) + "\"";
	SC_HANDLE service = CreateService(scm, serviceName, serviceName, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS,
		SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, cmdLine.c_str(),
		NULL, NULL, NULL, NULL, NULL);

	if(service == NULL) {
		PRINTERROR("CreateService");
		CloseServiceHandle(scm);
		return;
	}

	SERVICE_DESCRIPTION description = { const_cast<LPTSTR>(cmdLine.c_str()) };
	ChangeServiceConfig2(service, SERVICE_CONFIG_DESCRIPTION, &description);

	fprintf(stdout, "ADCH++ service \"%s\" successfully installed; command line:\n%s\n", serviceName, cmdLine.c_str());

	CloseServiceHandle(service);
	CloseServiceHandle(scm);
}

static void removeService() {
	SC_HANDLE scm = OpenSCManager(NULL, NULL, STANDARD_RIGHTS_WRITE);
	if(scm == NULL) {
		PRINTERROR("OpenSCManager");
		return;
	}

	SC_HANDLE service = OpenService(scm, serviceName, DELETE);

	if(service == NULL) {
		PRINTERROR("OpenService");
		CloseServiceHandle(scm);
		return;
	}

	if(!DeleteService(service)) {
		PRINTERROR("DeleteService");
		CloseServiceHandle(service);
		CloseServiceHandle(scm);
	}

	fprintf(stdout, "ADCH++ service \"%s\" successfully removed\n", serviceName);

	CloseServiceHandle(service);
	CloseServiceHandle(scm);
}

static void init() {
	//if(asService)
		//LOG(modName, versionString + " started as a service");
	//else
		//LOG(modName, versionString + " started from console");

	prepareHub(*core);
}

static void uninit() {
	//LOG(modName, versionString + " shut down");
}

static SERVICE_STATUS_HANDLE ssh = 0;
static SERVICE_STATUS ss;

void WINAPI handler(DWORD code) {
	switch(code) {
	case SERVICE_CONTROL_SHUTDOWN: // Fallthrough
	case SERVICE_CONTROL_STOP:
		if(core) {
			ss.dwCurrentState = SERVICE_STOP_PENDING;
			core->shutdown();
		} else {
			ss.dwCurrentState = SERVICE_STOPPED;
		}
		break;
	case SERVICE_CONTROL_INTERROGATE: break;
	default: ; //LOG(modName, "Unknown service handler code " + Util::toString(code));
	}

	if(!SetServiceStatus(ssh, &ss)) {
		//LOGERROR("handler::SetServiceStatus");
	}
}

static void WINAPI serviceStart(DWORD, TCHAR* argv[]) {
	ssh = ::RegisterServiceCtrlHandler(argv[0], handler);

	if(ssh == 0) {
		//LOGERROR("RegisterServiceCtrlHandler");
		uninit();
		return;
	}

	ss.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
	ss.dwCurrentState = SERVICE_START_PENDING;
	ss.dwControlsAccepted = SERVICE_ACCEPT_SHUTDOWN | SERVICE_ACCEPT_STOP;
	ss.dwWin32ExitCode = NO_ERROR;
	ss.dwCheckPoint = 0;
	ss.dwWaitHint = 10 * 1000;

	if(!SetServiceStatus(ssh, &ss)) {
		//LOGERROR("SetServiceStatus");
		uninit();
		return;
	}

	try {
		core = Core::create(configPath);

		init();
		ss.dwCurrentState = SERVICE_RUNNING;
		SetServiceStatus(ssh, &ss);
		core->run();
	} catch(const std::exception& e) {
		fprintf(stderr, "Failed to run service: %s\n", e.what());
		ss.dwWin32ExitCode = ERROR_SERVICE_SPECIFIC_ERROR;
		ss.dwServiceSpecificExitCode = 1;
	}

	ss.dwCurrentState = SERVICE_STOPPED;

	if(!SetServiceStatus(ssh, &ss)) {
		//LOGERROR("SetServiceStatus");
		uninit();
		return;
	}

	uninit();
}

static void runService() {
    SERVICE_TABLE_ENTRY   DispatchTable[] = {
		{ (LPTSTR)serviceName, &serviceStart },
		{ NULL, NULL }
    };

    if (!StartServiceCtrlDispatcher(DispatchTable)) {
		//LOGERROR("StartServiceCtrlDispatcher");
    }
}

BOOL WINAPI HandlerRoutine(DWORD dwCtrlType) {
	if(core && dwCtrlType == CTRL_C_EVENT) {
		core->shutdown();
		return TRUE;
	}

	return FALSE;
}

static int runConsole(bool managed) {
	SetConsoleCtrlHandler(&HandlerRoutine, TRUE);
	if(managed) {
		if(GetFileType(GetStdHandle(STD_INPUT_HANDLE)) != FILE_TYPE_PIPE) {
			fprintf(stderr, "The manager must supply a control pipe.\n");
			return 2;
		}
		setvbuf(stdout, nullptr, _IONBF, 0);
	}

	printf("Starting."); fflush(stdout);

	try {
		core = Core::create(configPath);

		if(managed) {
			// The signal is emitted even when file logging is disabled.
			core->getLogManager().signalLog().connect([](const string& line) {
				printf("%s\n", line.c_str());
			});
			// Closing the manager's end requests normal plugin shutdown.
			core->addTimedJob(250, [] {
				DWORD available;
				if(!PeekNamedPipe(GetStdHandle(STD_INPUT_HANDLE), nullptr, 0, nullptr, &available, nullptr))
					core->shutdown();
			});
		}
		printf("."); fflush(stdout);
		init();

		printf(".\n%s running%s\n", versionString.c_str(), managed ? "." : ", press ctrl-c to exit...");
		core->run();

		core.reset();
	} catch(const Exception& e) {
		printf("\n\nFATAL: Can't start ADCH++: %s\n", e.getError().c_str());
		core.reset();
		return 1;
	}

	uninit();
	return 0;
}

static void printUsage() {
	const char* text =
		"Usage: adchpp [[-c <configdir>] [-i <servicename> | -u <servicename>]] | [-v] | [-h]\n\n"
		"-c Specify the path of the configuration directory (default: .\\config)\n"
		"--managed Stream logs and stop on control pipe closure (Windows manager)\n"
		"-i <service name> Install a service instance (name defaults to 'adchppd-experimental')\n"
		"-u <service name> Uninstall a service instance\n"
		"-v Print version number\n"
		"-h Show this help message\n";

	printf(text);
}

int CDECL main(int argc, char* argv[]) {
	setlocale(LC_ALL, "");

	configPath = Util::getAppPath() + "config\\";

	int task = 0;
	bool managed = false;

	for(int i = 1; i < argc; ++i) {
		if(_tcscmp(argv[i], _T("-d")) == 0) {
			if(i+1 == argc) {
				// Not much to do...
				return 1;
			}

			i++;
			serviceName = argv[i];
			task = 1;
		} else if(_tcscmp(argv[i], _T("--managed")) == 0) {
			managed = true;
		} else if(_tcscmp(argv[i],_T("-c")) == 0) {
			if((i + 1) == argc) {
				printf("-c <directory>\n");
				return 1;
			}

			i++;
			string cfg = argv[i];
			if(cfg.empty()) {
				printf("-c <directory>\n");
				return 2;
			}

			if(!File::isAbsolutePath(cfg)) {
				printf("Config dir must be an absolute path\n");
				return 2;
			}

			if(cfg[cfg.length() - 1] != '\\') {
				cfg += '\\';
			}

			configPath = cfg;
		} else if(_tcscmp(argv[i], _T("-i")) == 0) {
			i++;
			serviceName = (i >= argc) ? serviceName : argv[i];
			task = 2;
		} else if(_tcscmp(argv[i], _T("-u")) == 0) {
			i++;
			serviceName = (i >= argc) ? serviceName : argv[i];
			task = 3;
		} else if(_tcscmp(argv[i], _T("-v")) == 0) {
			printf("%s compiled on " __DATE__ " " __TIME__ "\n", versionString.c_str());
			return 0;
		} else if(_tcscmp(argv[i], _T("-h")) == 0) {
			printUsage();
			return 0;
		} else {
			printf("Invalid parameter: %s\n", argv[i]);
			printUsage();
			return 4;
		}
	}

	if(task == 0 || task == 1) {
		ConfigUse use(configPath, true);
		if(use.inUse()) {
			fprintf(stderr, "This ADCH++ configuration is already in use or inaccessible.\n");
			return 1;
		}
		if(task == 0) return runConsole(managed);
		runService();
		core.reset();
		return 0;
	}
	switch(task) {
		case 2: installService(); break;
		case 3: removeService(); break;
	}

	return 0;
}
