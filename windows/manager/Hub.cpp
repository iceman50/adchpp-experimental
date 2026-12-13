// Copyright (C) 2026 iceman50. GPL-3.0-or-later.
#include "Hub.h"
#include "Xml.h"
#include "../ConfigUse.h"

#include <algorithm>
#include <ctime>
#include <tlhelp32.h>

namespace manager {
namespace {

void pipe(Handle& reader, Handle& writer, bool inheritReader) {
	SECURITY_ATTRIBUTES attributes{sizeof(attributes), nullptr, TRUE};
	HANDLE r, w;
	require(CreatePipe(&r, &w, &attributes, 65536), "Could not create a hub pipe.");
	reader.reset(r);
	writer.reset(w);
	require(SetHandleInformation(inheritReader ? w : r, HANDLE_FLAG_INHERIT, 0),
		"Could not configure the hub pipe.");
}

wstring formatPath(const wstring& pattern) {
	auto now = std::time(nullptr);
	std::tm local{};
	localtime_s(&local, &now);
	vector<wchar_t> result(pattern.size() + 1024);
	return std::wcsftime(result.data(), result.size(), pattern.c_str(), &local) ? result.data() : L"";
}

// A machine can have several ADCH++ installations. Filter by name before
// asking Windows for the full image path and compare the containing folder.
vector<DWORD> siblingDaemons(const fs::path& program) {
	vector<DWORD> result;
	auto raw = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if(raw == INVALID_HANDLE_VALUE) return result;
	Handle snapshot(raw);
	PROCESSENTRY32W entry{};
	entry.dwSize = sizeof(entry);
	if(!Process32FirstW(snapshot.get(), &entry)) return result;
	do {
		if(_wcsicmp(entry.szExeFile, L"adchppd.exe")) continue;
		Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID));
		if(!process) continue;
		wchar_t path[32768];
		DWORD size = std::size(path);
		if(!QueryFullProcessImageNameW(process.get(), 0, path, &size)) continue;
		fs::path image(path);
		std::error_code error;
		if(!_wcsicmp(image.filename().c_str(), L"adchppd.exe") &&
			fs::equivalent(image.parent_path(), program, error))
			result.push_back(entry.th32ProcessID);
	} while(Process32NextW(snapshot.get(), &entry));
	return result;
}
}

void Hub::detect(const fs::path& program, const fs::path& config, bool force) {
	auto now = GetTickCount64();
	if(managed() || (!force && now < nextDetection)) return;
	nextDetection = now + 1000;
	auto siblings = siblingDaemons(program);
	// A service may own this configuration even when its image path is
	// inaccessible. Older daemons only provide the executable path.
	const bool busy = ConfigUse::active(config.c_str());
	external = busy;
	siblingPid = 0;
	for(auto pid : siblings) {
		if(busy && ConfigUse::ownsConfig(config.c_str(), pid)) {
			siblingPid = pid;
			break;
		}
		if(!ConfigUse::tracksConfig(pid)) {
			external = true;
			if(siblings.size() == 1) siblingPid = pid;
		}
	}
	otherConfigs = !external && !siblings.empty();
	if(otherConfigs && siblings.size() == 1) siblingPid = siblings.front();
	if(external) finished = false;
}

wstring Hub::state() const {
	if(stopping()) return L"Hub stopping";
	if(managed()) return L"Running here   \u2022   PID " + std::to_wstring(GetProcessId(process.get()));
	if(external) return siblingPid ? L"Running externally   \u2022   PID " + std::to_wstring(siblingPid) :
		L"Running externally";
	if(otherConfigs) return siblingPid ? L"Other configuration active   \u2022   PID " + std::to_wstring(siblingPid) :
		L"Other configurations active";
	return L"Hub stopped";
}

void Hub::start(const fs::path& program, const fs::path& config) {
	detect(program, config, true);
	require(!running(), "The hub is already running.");
	auto daemon = program / "adchppd.exe";
	require(fs::is_regular_file(daemon), "Place the manager next to adchppd.exe.");
	Store disk(config);
	disk.checkIdle();
	require(disk.exists("adchpp.xml"), "Save initial setup before starting the hub.");
	validateXml("adchpp.xml", disk.read("adchpp.xml"));
	// The Windows daemon still accepts narrow paths through main().
	auto path = config.wstring();
	require(path.find(L'"') == wstring::npos, "Invalid configuration path.");
	if(path.back() == L'\\') path += L".";
	BOOL substituted = FALSE;
	if(GetACP() != CP_UTF8) {
		WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, path.c_str(), -1, nullptr, 0, nullptr, &substituted);
		require(!substituted, "This configuration path cannot be represented in the hub's Windows code page.");
	}
	wstring arguments = L"\"" + daemon.wstring() + L"\" --managed -c \"" + path + L"\"";
	Handle input, writer, reader, parent;
	pipe(input, parent, true);
	pipe(reader, writer, false);
	STARTUPINFOEXW info{};
	info.StartupInfo.cb = sizeof(info);
	info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
	info.StartupInfo.hStdInput = input.get();
	info.StartupInfo.hStdOutput = info.StartupInfo.hStdError = writer.get();
	HANDLE handles[] = {input.get(), writer.get()};
	SIZE_T size = 0;
	InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
	vector<BYTE> buffer(size);
	info.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
	require(InitializeProcThreadAttributeList(info.lpAttributeList, 1, 0, &size), "Cannot prepare the daemon process.");
	PROCESS_INFORMATION child{};
	bool ok = UpdateProcThreadAttribute(info.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
		handles, sizeof(handles), nullptr, nullptr) &&
		CreateProcessW(daemon.c_str(), arguments.data(), nullptr, nullptr, TRUE,
			CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, program.c_str(), &info.StartupInfo, &child);
	auto error = GetLastError();
	DeleteProcThreadAttributeList(info.lpAttributeList);
	require(ok, "Could not start adchppd.exe. Windows error " + std::to_string(error) + ".");
	CloseHandle(child.hThread);
	process.reset(child.hProcess);
	siblingPid = 0;
	otherConfigs = false;
	control = std::move(parent);
	output = std::move(reader);
	partial.clear();
	finished = false;
}

void Hub::follow(const fs::path& folder, const string& pattern) {
	if(managed()) return;
	logPattern = pattern.empty() ? L"" : (folder / fs::u8path(pattern)).wstring();
	currentLog.clear();
	offset = 0;
	partial.clear();
	finished = false;
}

string Hub::readLog() {
	if(logPattern.empty() || finished) return {};
	auto name = formatPath(logPattern);
	auto file = CreateFileW(name.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
		nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if(file == INVALID_HANDLE_VALUE) return {};
	Handle handle(file);
	LARGE_INTEGER size{}, pos{};
	if(!GetFileSizeEx(file, &size)) return {};
	if(name != currentLog || size.QuadPart < offset) {
		currentLog = name;
		offset = std::max(0LL, size.QuadPart - 65536);
		partial.clear();
	}
	pos.QuadPart = offset;
	if(size.QuadPart == offset || !SetFilePointerEx(file, pos, nullptr, FILE_BEGIN)) return {};
	char buffer[65536];
	DWORD count;
	if(!ReadFile(file, buffer, sizeof buffer, &count, nullptr)) return {};
	offset += count;
	return string(buffer, count);
}

wstring Hub::poll() {
	if(managed()) {
		// Read only available bytes. Never wait for a child on the UI thread.
		char buffer[65536];
		DWORD available, count;
		if(PeekNamedPipe(output.get(), nullptr, 0, nullptr, &available, nullptr) && available) {
			if(ReadFile(output.get(), buffer, std::min<DWORD>(available, sizeof buffer), &count, nullptr))
				partial.append(buffer, count);
		} else if(WaitForSingleObject(process.get(), 0) == WAIT_OBJECT_0) {
			DWORD code = 0;
			GetExitCodeProcess(process.get(), &code);
			partial += "\nHub stopped (exit code " + std::to_string(code) + ").\n";
			process.reset();
			control.reset();
			output.reset();
			nextDetection = 0;
			finished = true;
		}
	} else {
		partial += readLog();
	}
	auto end = partial.rfind('\n');
	if(end == string::npos && partial.size() < 65536) return {};
	auto bytes = partial.substr(0, end == string::npos ? string::npos : end + 1);
	partial.erase(0, bytes.size());
	// A rotated log can start in the middle of a UTF-8 sequence.
	auto length = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), bytes.size(), nullptr, 0);
	wstring result(length, L' ');
	MultiByteToWideChar(CP_UTF8, 0, bytes.data(), bytes.size(), result.data(), length);
	return windowsLines(utf8(result));
}

wstring Hub::status() const {
	if(stopping()) return L"Stopping the hub and saving plugin data...";
	if(managed()) return L"Streaming adchppd.exe console output and hub log events.";
	if(external && logPattern.empty()) return L"File logging is off. Enable it to see output from an external hub.";
	if(finished) return L"Hub stopped. Start again or reload to follow the log.";
	if(logPattern.empty()) return L"File logging is off. Start the hub here to see live output.";
	return (currentLog.empty() ? L"Waiting for log   " : L"Following log   ") + formatPath(logPattern);
}

} // namespace manager
