// Copyright (C) 2026 iceman50. GPL-3.0-or-later.
#include "Config.h"
#include "Xml.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include "../ConfigUse.h"

#include <algorithm>
#include <charconv>
#include <set>

namespace manager {

void require(bool ok, const string& message) {
	if(!ok) throw std::runtime_error(message);
}

wstring wide(const string& text) {
	if(text.empty()) return {};
	auto size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), text.size(), nullptr, 0);
	require(size > 0, "The file must contain valid UTF-8.");
	wstring result(size, L'\0');
	MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), text.size(), result.data(), size);
	return result;
}

string utf8(const wstring& text) {
	if(text.empty()) return {};
	auto size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), text.size(), nullptr, 0, nullptr, nullptr);
	require(size > 0, "Invalid Unicode text.");
	string result(size, '\0');
	WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), text.size(), result.data(), size, nullptr, nullptr);
	return result;
}

wstring windowsLines(const string& text) {
	string result;
	for(char c : text) {
		if(c == '\n' && (result.empty() || result.back() != '\r')) result += '\r';
		result += c;
	}
	return wide(result);
}

string fileLines(const wstring& text) {
	string result;
	for(char c : utf8(text)) {
		if(c == '\n' && !result.empty() && result.back() == '\r') result.pop_back();
		result += c;
	}
	return result;
}

bool IgnoreCase::operator()(const string& a, const string& b) const {
	return CompareStringOrdinal(wide(a).c_str(), -1, wide(b).c_str(), -1, TRUE) == CSTR_LESS_THAN;
}

const Json& catalog() {
	static const auto data = Json::parse(
#include "Catalog.inc"
	);
	return data;
}

int integer(const string& text, const string& name, int minimum, int maximum) {
	int value = 0;
	auto end = text.data() + text.size();
	auto parsed = std::from_chars(text.data(), end, value);
	require(parsed.ec == std::errc() && parsed.ptr == end && value >= minimum && value <= maximum,
		name + " must be a whole number between " + std::to_string(minimum) + " and " + std::to_string(maximum) + ".");
	return value;
}

void validateIp(const string& value, int family) {
	if(value.empty()) return;
	IN6_ADDR addr{};
	require(InetPtonW(family == 4 ? AF_INET : AF_INET6, wide(value).c_str(), &addr) == 1,
		"Enter a valid IPv" + std::to_string(family) + " bind address.");
}

string canonicalIPv6(const string& value) {
	IN6_ADDR address{};
	wchar_t result[INET6_ADDRSTRLEN]{};
	if(InetPtonW(AF_INET6, wide(value).c_str(), &address) != 1 ||
		!InetNtopW(AF_INET6, &address, result, INET6_ADDRSTRLEN)) return {};
	return utf8(result);
}

vector<string> localAddresses(int family) {
	ULONG size = 16384;
	vector<BYTE> buffer;
	ULONG status;
	IP_ADAPTER_ADDRESSES* adapters;
	do {
		buffer.resize(size);
		adapters = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
		status = GetAdaptersAddresses(family == 4 ? AF_INET : AF_INET6,
			GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
			nullptr, adapters, &size);
	} while(status == ERROR_BUFFER_OVERFLOW);
	vector<string> result;
	if(status != NO_ERROR) return result;
	for(auto a = adapters; a; a = a->Next) {
		if(a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
		for(auto u = a->FirstUnicastAddress; u; u = u->Next) {
			if(u->DadState != IpDadStatePreferred || !u->Address.lpSockaddr) continue;
			auto address = u->Address.lpSockaddr;
			wchar_t value[INET6_ADDRSTRLEN]{};
			if(family == 6 && address->sa_family == AF_INET6) {
				auto& ip = reinterpret_cast<sockaddr_in6*>(address)->sin6_addr;
				if(IN6_IS_ADDR_LINKLOCAL(&ip) || IN6_IS_ADDR_LOOPBACK(&ip) ||
					IN6_IS_ADDR_UNSPECIFIED(&ip) || u->SuffixOrigin == IpSuffixOriginRandom) continue;
				InetNtopW(AF_INET6, &ip, value, INET6_ADDRSTRLEN);
			} else if(family == 4 && address->sa_family == AF_INET) {
				auto& ip = reinterpret_cast<sockaddr_in*>(address)->sin_addr;
				if((ntohl(ip.s_addr) >> 16) == 0xa9fe || (ntohl(ip.s_addr) >> 24) == 127) continue;
				InetNtopW(AF_INET, &ip, value, INET6_ADDRSTRLEN);
			}
			if(*value && std::find(result.begin(), result.end(), utf8(value)) == result.end())
				result.push_back(utf8(value));
		}
	}
	return result;
}

Json parseJson(const string& text, const string& name) {
	try {
		return Json::parse(text);
	} catch(const Json::parse_error& e) {
		// A parser diagnostic can quote part of a password.
		throw std::runtime_error(name + " contains invalid JSON near byte " + std::to_string(e.byte) + ".");
	} catch(const Json::exception&) {
		throw std::runtime_error(name + " contains an invalid JSON value.");
	}
}

static bool validCid(const string& cid) {
	return cid.size() == 39 && cid.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ234567") == string::npos &&
		string("AIQY").find(cid.back()) != string::npos;
}

void validateUsers(const Json& users) {
	require(users.is_array(), "users.txt must be an array of accounts.");
	std::set<string> nicks, cids;
	for(auto& user : users) {
		require(user.is_object(), "Invalid account record.");
		auto nick = user.value("nick", "");
		auto cid = user.value("cid", "");
		require(!nick.empty() || !cid.empty(), "Each account needs a nickname or CID.");
		auto characters = wide(nick);
		require(std::none_of(characters.begin(), characters.end(), [](wchar_t c) {
			return c <= 32 || iswspace(c) || iswcntrl(c);
		}), "Nicknames cannot contain spaces or control characters.");
		require(nick.empty() || nicks.insert(nick).second, "Two accounts use the same nickname.");
		if(!cid.empty()) {
			require(validCid(cid), "A CID needs 39 uppercase Base32 characters ending in A, I, Q or Y.");
			require(cids.insert(cid).second, "Two accounts use the same CID.");
		}
		require(user.contains("level") && user.at("level").is_number_integer(), "Account level must be an integer.");
		integer(user.at("level").dump(), "Account level", 1);
		require(!user.value("password", "").empty(), "Each account needs a password.");
	}
}

void validateLua(const string& name, const Json& settings) {
	require(settings.is_object(), name + " must be a JSON object.");
	const auto& options = catalog().at("lua").at(name);
	for(auto& [key, value] : settings.items()) {
		if(!options.contains(key)) continue;
		if(options.at(key).at("numeric").get<bool>()) {
			require(value.is_number(), key + " needs a number.");
			if(name == "settings.txt") {
				bool flag = key == "allownickchange" || key == "allowreg" || key == "announcecfg" ||
					key == "passinlist" || key == "sendversion" || key == "history_method";
				integer(value.dump(), key, key == "maxusers" ? -1 : key == "oplevel" ? 1 : 0, flag ? 1 : INT_MAX);
			}
		} else {
			require(value.is_string(), key + " needs text.");
			if(key == "botcid") require(validCid(value.get<string>()), "Invalid bot CID.");
			if(key == "name" || key == "botname") require(!value.get<string>().empty(), key + " cannot be empty.");
		}
	}
}

static void validateBoards(const Xml& xml) {
	for(auto& options : xml.select("Settings")) {
		require(!options.attr("IndexFile", "BBS0.index").empty(), "IndexFile cannot be empty.");
		integer(options.attr("MaxPostsPerBoard", "5000"), "MaxPostsPerBoard", 1, 1000000);
		integer(options.attr("PostInterval", "60"), "PostInterval", 0, 86400);
		integer(options.attr("MaxSubscriptions", "8"), "MaxSubscriptions", 1, 1024);
		integer(options.attr("CompactEvery", "256"), "CompactEvery", 0, 1000000);
	}
	std::set<string, IgnoreCase> names;
	const std::set<string, IgnoreCase> roles = {"guest", "registered", "operator", "superuser", "owner", "none"};
	for(auto& board : xml.select("Boards/Board")) {
		auto id = board.attr("Name");
		require(!id.empty() && id.size() <= 64 &&
			id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") == string::npos,
			"Use 1 to 64 letters, numbers, periods, hyphens or underscores for board names.");
		require(names.insert(id).second, "Board names must be unique.");
		auto size = board.attr("MaxSize", "262144");
		uint64_t bytes = 0;
		auto end = size.data() + size.size();
		auto parsed = std::from_chars(size.data(), end, bytes);
		require(parsed.ec == std::errc() && parsed.ptr == end && bytes, "MaxSize must be a positive integer.");
		integer(board.attr("ReplayDays", "0"), "ReplayDays", 0, 365000);
		for(auto key : {"Subscribe", "Post", "Reply", "WithdrawOwn", "WithdrawAny"})
			require(roles.count(board.attr(key, "guest")), string("Invalid board permission for ") + key + ".");
	}
}

void validateXml(const string& name, const string& text) {
	Xml xml(text);
	if(!_stricmp(name.c_str(), "adchpp.xml")) {
		require(xml.name() == "ADCHubPlusPlus", "Expected the ADCHubPlusPlus root element.");
		require(!xml.setting("HubName", "ADCH++").empty(), "Enter a hub name.");
		int logging = integer(xml.setting("Log", "1"), "Log", 0, 1);
		require(!logging || !xml.setting("LogFile", "logs/adchpp%Y%m.log").empty(), "Enter a log file name.");
		int buffer = integer(xml.setting("BufferSize", "4096"), "BufferSize", 256);
		integer(xml.setting("MaxBufferSize", "65536"), "MaxBufferSize", buffer);
		integer(xml.setting("OverflowLimit", "25"), "OverflowLimit", 0, 100);
		for(auto key : {"MaxCommandSize", "OverflowTimeout", "DisconnectTimeout", "LogTimeout"})
			integer(xml.setting(key, "0"), key);
		auto servers = xml.select("Servers/Server");
		require(!servers.empty(), "At least one listener is required.");
		for(auto& server : servers) {
			integer(server.attr("Port"), "Port", 1, 65535);
			for(auto family : {4, 6}) {
				auto suffix = std::to_string(family);
				validateIp(server.attr("BindAddress" + suffix), family);
				auto host = server.attr("HubAddress" + suffix);
				require(host.find_first_of(" \t\r\n/\\[]") == string::npos, "Enter a hostname or address without a port or scheme.");
				if(host.find(':') != string::npos) validateIp(host, family);
			}
			if(integer(server.attr("TLS", "0"), "TLS", 0, 1)) {
				require(!server.attr("Certificate").empty() && !server.attr("PrivateKey").empty(),
					"TLS requires both a certificate and a private key.");
				integer(server.attr("MinVersion", "2"), "Minimum TLS version", 0, 3);
				integer(server.attr("SecurityLevel", "1"), "Security level", 0, 5);
			}
		}
		std::set<string, IgnoreCase> plugins;
		for(auto& plugin : xml.select("Plugins/Plugin")) {
			require(!plugin.text().empty() && plugins.insert(plugin.text()).second,
				"Plugin names must be unique and non-empty.");
		}
	} else if(!_stricmp(name.c_str(), "HBRI.xml")) {
		require(xml.name() == "HBRI" && !xml.select("Settings").empty(), "Expected HBRI settings.");
		auto settings = xml.select("Settings").front();
		if(!settings.attr("Port").empty()) integer(settings.attr("Port"), "Port", 1, 65535);
		integer(settings.attr("TokenLifetime", "20"), "Token lifetime", 2, 120);
	} else if(!_stricmp(name.c_str(), "Script.xml")) {
		require(xml.name() == "ScriptPlugin", "Expected the ScriptPlugin root element.");
	} else if(!_stricmp(name.c_str(), "BBS0.xml") || !_stricmp(name.c_str(), "RTF0.xml")) {
		require(!_stricmp((xml.name() + ".xml").c_str(), name.c_str()), "Unexpected plugin XML root.");
		if(!_stricmp(name.c_str(), "BBS0.xml")) validateBoards(xml);
	}
}

} // namespace manager
