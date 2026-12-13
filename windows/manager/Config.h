// Copyright (C) 2026 iceman50. GPL-3.0-or-later.
#pragma once

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace manager {

namespace fs = std::filesystem;
using Json = nlohmann::json;
using std::string;
using std::wstring;
using std::vector;

wstring wide(const string& text);
string utf8(const wstring& text);
wstring windowsLines(const string& text);
string fileLines(const wstring& text);
int integer(const string& text, const string& name, int minimum = 0, int maximum = INT_MAX);
void require(bool ok, const string& message);
const Json& catalog();
Json parseJson(const string& text, const string& name);
void validateUsers(const Json& users);
void validateLua(const string& name, const Json& settings);
void validateXml(const string& name, const string& text);
void validateIp(const string& value, int family);
string canonicalIPv6(const string& value);
vector<string> localAddresses(int family);

struct IgnoreCase {
	bool operator()(const string& a, const string& b) const;
};
using Changes = std::map<string, string, IgnoreCase>;

// Each editor keeps the exact input bytes until Save to detect stale edits.
class Store {
public:
	explicit Store(fs::path directory) : dir(std::move(directory)) {}
	fs::path dir;
	void reload() { originals.clear(); }
	bool exists(const string& name);
	string read(const string& name);
	Json json(const string& name);
	vector<string> files(bool plugins);
	void save(const Changes& changes);
	void checkIdle() const;
private:
	std::map<string, std::optional<string>, IgnoreCase> originals;
	const std::optional<string>& original(const string& name);
};

} // namespace manager
