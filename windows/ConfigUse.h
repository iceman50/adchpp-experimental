// Copyright (C) 2026 iceman50. GPL-3.0-or-later.
#pragma once

#include <windows.h>
#include <string>

// Hold the event while the hub owns Lua's files, or during a manager save.
// Use the directory identity so aliases, case and service sessions agree.
class ConfigUse {
public:
	explicit ConfigUse(const std::basic_string<TCHAR>& directory, bool daemon = false) {
		auto name = configName(directory);
		if(name.empty()) return;
		event = CreateEventW(nullptr, TRUE, FALSE, name.c_str());
		busy = !event || GetLastError() == ERROR_ALREADY_EXISTS;
		// Distinguish a daemon that locks another -c folder from a legacy
		// executable that does not participate in configuration locking.
		if(daemon && acquired()) {
			auto pid = GetCurrentProcessId();
			marker = CreateEventW(nullptr, TRUE, FALSE, processName(pid).c_str());
			// Several processes can run the same executable with different -c paths.
			owner = CreateEventW(nullptr, TRUE, FALSE, ownerName(name, pid).c_str());
		}
	}
	~ConfigUse() {
		if(owner) CloseHandle(owner);
		if(marker) CloseHandle(marker);
		if(event) CloseHandle(event);
	}
	ConfigUse(const ConfigUse&) = delete;
	ConfigUse& operator=(const ConfigUse&) = delete;
	bool acquired() const { return event && !busy; }
	bool inUse() const { return busy; }

	// Observation must never create or keep a lock that blocks startup.
	static bool active(const std::basic_string<TCHAR>& directory) { return exists(configName(directory)); }
	static bool tracksConfig(DWORD pid) { return exists(processName(pid)); }
	static bool ownsConfig(const std::basic_string<TCHAR>& directory, DWORD pid) {
		auto name = configName(directory);
		return !name.empty() && exists(ownerName(name, pid));
	}

private:
	static bool exists(const std::wstring& name) {
		if(name.empty()) return false;
		HANDLE handle = OpenEventW(SYNCHRONIZE, FALSE, name.c_str());
		if(!handle) return GetLastError() == ERROR_ACCESS_DENIED;
		CloseHandle(handle);
		return true;
	}
	static std::wstring processName(DWORD pid) {
		return L"Global\\ADCHPP.Daemon." + std::to_wstring(pid);
	}
	static std::wstring ownerName(const std::wstring& name, DWORD pid) {
		return name + L".PID." + std::to_wstring(pid);
	}
	static std::wstring configName(std::basic_string<TCHAR> directory) {
		while(directory.size() > 3 && (directory.back() == '\\' || directory.back() == '/'))
			directory.pop_back();
		HANDLE dir = CreateFile(directory.c_str(), FILE_READ_ATTRIBUTES,
			FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
			OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
		if(dir == INVALID_HANDLE_VALUE) return {};
		BY_HANDLE_FILE_INFORMATION info{};
		bool ok = GetFileInformationByHandle(dir, &info);
		CloseHandle(dir);
		if(!ok) return {};

		return L"Global\\ADCHPP.Config." + std::to_wstring(info.dwVolumeSerialNumber) +
			L"." + std::to_wstring(info.nFileIndexHigh) + L"." + std::to_wstring(info.nFileIndexLow);
	}
	HANDLE event = nullptr;
	HANDLE marker = nullptr;
	HANDLE owner = nullptr;
	bool busy = false;
};
