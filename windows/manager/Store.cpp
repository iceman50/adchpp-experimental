// Copyright (C) 2026 iceman50. GPL-3.0-or-later.
#include "Config.h"
#include "Xml.h"
#include "../ConfigUse.h"
#include <objbase.h>

#include <fstream>
#include <set>

namespace manager {
namespace {

constexpr size_t maxFile = 64 * 1024 * 1024;

bool isName(const string& name) {
	return !name.empty() && name.find_first_of("\\/:*?\"<>|\r\n") == string::npos &&
		name.back() != '.' && name.back() != ' ' && name.find('\0') == string::npos;
}

std::optional<string> readFile(const fs::path& file) {
	if(!fs::exists(file)) return std::nullopt;
	auto name = file.filename().u8string();
	require(fs::is_regular_file(file) && !(GetFileAttributesW(file.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT),
		"Expected a regular configuration file for " + name + ".");
	auto size = fs::file_size(file);
	require(size <= maxFile, name + " exceeds the 64 MiB editor limit.");
	std::ifstream in(file, std::ios::binary);
	string contents(size, '\0');
	require(in.read(contents.data(), size) && in.peek() == EOF, "Cannot read " + name + ". Try reloading.");
	require(contents.find('\0') == string::npos, name + " contains binary data.");
	return contents;
}

void validate(const string& name, const string& text) {
	require(text.size() <= maxFile, name + " exceeds the 64 MiB editor limit.");
	auto ext = fs::u8path(name).extension().u8string();
	if(!_stricmp(ext.c_str(), ".xml")) validateXml(name, text);
	else if(!_stricmp(name.c_str(), "users.txt")) validateUsers(parseJson(text, name));
	else if(catalog().at("lua").contains(name)) validateLua(name, parseJson(text, name));
	else if(!_stricmp(ext.c_str(), ".json") || !_stricmp(name.c_str(), "bans.txt") ||
		!_stricmp(name.c_str(), "history.txt")) parseJson(text, name);
	else require(!_stricmp(ext.c_str(), ".txt"), "Unsupported file type.");
}

// Stage every file before replacing any. ReplaceFile preserves the original
// ACL. Leave an old copy for manual recovery only if rolling back fails.
struct Staged {
	fs::path dest, temp, backup;
	bool installed = false;
	~Staged() {
		if(!temp.empty()) DeleteFileW(temp.c_str());
	}
	void prepare(const fs::path& file, const string& contents, bool existing) {
		dest = file;
		GUID guid;
		require(SUCCEEDED(CoCreateGuid(&guid)), "Cannot generate a temporary file name.");
		wchar_t id[40];
		StringFromGUID2(guid, id, 40);
		auto path = file.parent_path() / id;
		HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
		require(h != INVALID_HANDLE_VALUE, "Cannot write to this folder. Choose a writable configuration folder or check permissions.");
		temp = path;
		DWORD written = 0;
		bool ok = WriteFile(h, contents.data(), contents.size(), &written, nullptr) &&
			written == contents.size() && FlushFileBuffers(h);
		CloseHandle(h);
		require(ok, "Failed writing " + file.filename().u8string() + ".");
		if(existing) backup = path.wstring() + L".previous";
	}
	void install() {
		installed = backup.empty() ? MoveFileW(temp.c_str(), dest.c_str()) :
			ReplaceFileW(dest.c_str(), temp.c_str(), backup.c_str(), 0, nullptr, nullptr);
		require(installed, "Cannot replace " + dest.filename().u8string() + ". Check permissions and open files.");
		temp.clear();
	}
	bool rollback() {
		if(!backup.empty()) {
			if(GetFileAttributesW(backup.c_str()) == INVALID_FILE_ATTRIBUTES)
				return !installed && GetFileAttributesW(dest.c_str()) != INVALID_FILE_ATTRIBUTES;
			return MoveFileExW(backup.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING);
		}
		return !installed || DeleteFileW(dest.c_str());
	}
};
}

const std::optional<string>& Store::original(const string& name) {
	require(isName(name), "Invalid configuration file name.");
	auto it = originals.find(name);
	if(it == originals.end()) it = originals.emplace(name, readFile(dir / fs::u8path(name))).first;
	return it->second;
}

bool Store::exists(const string& name) { return original(name).has_value(); }

string Store::read(const string& name) {
	const auto& bytes = original(name);
	if(!bytes) {
		for(auto& [key, value] : catalog().at("xml").items())
			if(!_stricmp(key.c_str(), name.c_str())) return value.get<string>();
		return "";
	}
	return bytes->compare(0, 3, "\xef\xbb\xbf") == 0 ? bytes->substr(3) : *bytes;
}

Json Store::json(const string& name) {
	bool accounts = !_stricmp(name.c_str(), "users.txt");
	auto bytes = read(name);
	if(!exists(name) || bytes.empty()) {
		require(!fs::exists(dir / fs::u8path(name + ".tmp")),
			"Restore the Lua backup " + name + ".tmp before editing this file.");
		return accounts ? Json::array() : Json::object();
	}
	auto data = parseJson(bytes, name);
	require(accounts ? data.is_array() : data.is_object(), "Unexpected JSON structure in " + name + ".");
	return data;
}

vector<string> Store::files(bool plugins) {
	std::set<string, IgnoreCase> found;
	if(plugins) {
		for(auto& [name, _] : catalog().at("xml").items()) found.insert(name);
		for(auto& plugin : Xml(read("adchpp.xml")).select("Plugins/Plugin")) {
			auto name = fs::u8path(plugin.text()).filename().u8string();
			if(isName(name) && _stricmp(name.c_str(), "Bloom")) found.insert(name + ".xml");
		}
		found.erase("adchpp.xml");
	} else {
		found = {"motd.txt", "rules.txt", "about.txt", "adchpp.xml"};
		for(auto& [name, _] : catalog().at("lua").items()) found.insert(name);
	}
	if(fs::is_directory(dir)) {
		for(auto& entry : fs::directory_iterator(dir)) {
			auto name = entry.path().filename().u8string();
			auto ext = entry.path().extension().u8string();
			if(!isName(name) || !entry.is_regular_file() || !_stricmp(name.c_str(), "users.txt")) continue;
			if(plugins ? (!_stricmp(ext.c_str(), ".xml") && _stricmp(name.c_str(), "adchpp.xml")) :
				(!_stricmp(ext.c_str(), ".txt") || !_stricmp(ext.c_str(), ".json"))) found.insert(name);
		}
	}
	vector<string> result(found.begin(), found.end());
	if(!plugins) std::rotate(result.begin(), std::find(result.begin(), result.end(), "motd.txt"), result.end());
	return result;
}

void Store::checkIdle() const {
	if(fs::exists(dir)) require(ConfigUse(dir.c_str()).acquired(),
		"Stop the hub or service using this folder before continuing.");
}

void Store::save(const Changes& changes) {
	for(auto& [name, text] : changes) {
		require(isName(name), "Invalid file name.");
		validate(name, text);
	}
	fs::create_directories(dir);
	ConfigUse use(dir.c_str());
	require(use.acquired(), "Stop the hub or service using this folder before saving.");
	vector<Staged> pending(changes.size());
	size_t count = 0;
	for(auto& [name, text] : changes) {
		auto file = dir / fs::u8path(name);
		auto it = originals.find(name);
		require(it != originals.end(), "Reload " + name + " before editing it.");
		require(it->second == readFile(file), name + " changed on disk. Reload before saving.");
		if(it->second != text) pending[count++].prepare(file, text, it->second.has_value());
	}
	try {
		for(size_t i = 0; i < count; ++i) pending[i].install();
	} catch(...) {
		bool restored = true;
		for(size_t i = count; i > 0; --i) restored &= pending[i - 1].rollback();
		require(restored, "Rollback failed. Check the configuration folder and .previous files before restarting.");
		throw;
	}
	reload();
	for(auto& item : pending) {
		if(!item.backup.empty()) require(DeleteFileW(item.backup.c_str()),
			"Saved, but a .previous file remains in the configuration folder. Protect it like the original.");
	}
}

} // namespace manager
