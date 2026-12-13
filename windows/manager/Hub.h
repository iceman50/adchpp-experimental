// Copyright (C) 2026 iceman50. GPL-3.0-or-later.
#pragma once

#include "Config.h"
#include <windows.h>
#include <memory>

namespace manager {

struct Close {
	void operator()(HANDLE h) const { CloseHandle(h); }
};
using Handle = std::unique_ptr<void, Close>;

class Hub {
public:
	// Only a child launched here has a control pipe and captured output.
	bool managed() const { return !!process; }
	bool running() const { return managed() || external; }
	bool stopping() const { return managed() && !control; }
	void detect(const fs::path& program, const fs::path& config, bool force = false);
	wstring state() const;
	void start(const fs::path& program, const fs::path& config);
	void stop() { control.reset(); }
	void follow(const fs::path& folder, const string& pattern);
	wstring poll();
	wstring status() const;

private:
	Handle process, output, control;
	ULONGLONG nextDetection = 0;
	bool external = false;
	bool otherConfigs = false;
	DWORD siblingPid = 0;
	wstring logPattern, currentLog;
	long long offset = 0;
	string partial;
	bool finished = false;
	string readLog();
};

} // namespace manager
