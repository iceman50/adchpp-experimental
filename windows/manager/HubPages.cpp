// Copyright (C) 2026 iceman50. GPL-3.0-or-later.
#include "Manager.h"
#include <ctime>

namespace manager {
namespace {
const char* coreName = "adchpp.xml";
const char* settingsName = "settings.txt";

string effective(const Xml& core, const Json& settings, const string& field) {
	bool name = field == "name";
	return settings.value(field, core.setting(name ? "HubName" : "Description", name ? "ADCH++" : ""));
}

void loadAddresses(Xml& server, ComboBox* bind4, ComboBox* bind6, ComboBox* host4, ComboBox* host6) {
	bind4->setText(wide(server.attr("BindAddress4")));
	bind6->setText(wide(server.attr("BindAddress6")));
	host4->setText(wide(server.attr("HubAddress4")));
	host6->setText(wide(server.attr("HubAddress6")));
}

void setAddresses(Xml& server, ComboBox* bind4, ComboBox* bind6, ComboBox* host4, ComboBox* host6) {
	server.setAttr("BindAddress4", value(bind4));
	server.setAttr("BindAddress6", value(bind6));
	server.setAttr("HubAddress4", value(host4));
	server.setAttr("HubAddress6", value(host6));
}

string advertised(Xml& server) {
	auto host = server.attr("HubAddress4");
	if(host.empty()) host = server.attr("HubAddress6");
	if(host.empty()) return "";
	if(host.find(':') != string::npos) host = "[" + host + "]";
	return (server.attr("TLS") == "1" ? "adcs://" : "adc://") + host + ":" + server.attr("Port");
}
}

void Manager::addresses(ComboBox* bind4, ComboBox* bind6, ComboBox* host4, ComboBox* host6) {
	for(int family : {4, 6}) {
		auto bind = family == 4 ? bind4 : bind6;
		auto host = family == 4 ? host4 : host6;
		bind->clear();
		host->clear();
		bind->addValue(family == 4 ? L"0.0.0.0" : L"::");
		bind->addValue(family == 4 ? L"127.0.0.1" : L"::1");
		for(auto& ip : localAddresses(family)) {
			bind->addValue(wide(ip));
			host->addValue(wide(ip));
		}
		host->getTextBox()->setCue(L"Address or DNS name");
		bind->getTextBox()->setCue(L"Optional");
	}
}

void Manager::suggest(ComboBox* bind4, ComboBox* bind6, ComboBox* host4, ComboBox* host6) {
	addresses(bind4, bind6, host4, host6);
	auto ip4 = host4->size() ? host4->getValue(0) : L"";
	auto ip6 = host6->size() ? host6->getValue(0) : L"";
	if(ip4.empty() && ip6.empty()) ip4 = L"127.0.0.1";
	bind4->setText(ip4);
	bind6->setText(ip6);
	host4->setText(ip4);
	host6->setText(ip6);
	changed();
	status->setText(L"Review these local addresses. Set the public host or DNS name if clients connect from outside.");
}

// access.lua can override both fields after the daemon has read adchpp.xml.
void Manager::syncIdentity(Changes& changes, Xml& core, const string& name, const string& description) {
	auto settings = store.json(settingsName);
	auto before = settings;
	if(effective(core, settings, "name") != name || core.setting("HubName") != name) {
		core.setSetting("HubName", name);
		if(settings.contains("name")) settings["name"] = name;
	}
	if(effective(core, settings, "description") != description || core.setting("Description") != description) {
		core.setSetting("Description", description);
		if(settings.contains("description")) settings["description"] = description;
	}
	if(settings != before) changes[settingsName] = settings.dump(2) + "\n";
}

void Manager::setupPage() {
	auto g = page(Setup, {30, 28, 28, 28, 27, 28, 28, 28, 28, 28, 28, 28, 28, 0}, {132, 0, 110, 0});
	g->setSpacing(6);
	auto intro = label(g, 0, 0, L"", 4, true);
	label(g, 1, 0, L"Hub name");
	auto name = edit(g, 1, 1);
	label(g, 1, 2, L"TCP port");
	auto port = edit(g, 1, 3);
	label(g, 2, 0, L"Description");
	auto description = edit(g, 2, 1, 3);
	auto bind4 = combo(g, 5, 1, true);
	auto bind6 = combo(g, 6, 1, true);
	auto host4 = combo(g, 5, 3, true);
	auto host6 = combo(g, 6, 3, true);
	button(g, 3, 0, L"Use local IPs", [=] { suggest(bind4, bind6, host4, host6); });
	label(g, 3, 1, L"Select an address or type 0.0.0.0 and :: for all interfaces.", 3);
	label(g, 4, 1, L"Bind on this PC", 1, true);
	label(g, 4, 3, L"Host clients use", 1, true);
	label(g, 5, 0, L"IPv4");
	label(g, 6, 0, L"IPv6");
	auto tls = check(g, 7, 0, L"Enable TLS");
	label(g, 7, 1, L"Use your PEM files or run Generate_certs.cmd in the program folder first.", 3);
	label(g, 8, 0, L"Certificate");
	auto cert = edit(g, 8, 1, 3);
	label(g, 9, 0, L"Private key");
	auto key = edit(g, 9, 1, 3);
	auto updateTls = [=] { cert->setEnabled(tls->getChecked()); key->setEnabled(tls->getChecked()); };
	tls->onClicked(updateTls);
	auto adminInfo = label(g, 10, 0, L"", 4, true);
	label(g, 11, 0, L"Administrator");
	auto admin = edit(g, 11, 1);
	label(g, 11, 2, L"Level");
	auto level = edit(g, 11, 3);
	label(g, 12, 0, L"Password");
	auto password = edit(g, 12, 1, 1, ES_PASSWORD);
	label(g, 12, 2, L"Repeat");
	auto repeat = edit(g, 12, 3, 1, ES_PASSWORD);
	label(g, 13, 0, L"Protect the configuration folder. The Lua account file stores passwords in plain text.", 4);

	auto& page = pages[Setup];
	page.load = [=] {
		bool existing = store.exists(coreName);
		intro->setText(existing ? L"Edit the hub and first listener. Other listeners and plugin settings stay in place." :
			L"Set up a new hub with the bundled plugins. The initial listener is local to this PC.");
		Xml core(store.read(coreName));
		auto settings = store.json(settingsName);
		name->setText(wide(effective(core, settings, "name")));
		description->setText(wide(effective(core, settings, "description")));
		auto server = core.ensure("Servers").ensure("Server");
		addresses(bind4, bind6, host4, host6);
		if(!existing) server.setAttr("BindAddress4", "127.0.0.1");
		loadAddresses(server, bind4, bind6, host4, host6);
		if(existing && value(bind4).empty() && value(bind6).empty()) {
			auto legacy = server.attr("BindAddress");
			auto target = legacy.find(':') == string::npos ? bind4 : bind6;
			target->getTextBox()->setCue(legacy.empty() ? L"System default" : L"Legacy: " + wide(legacy));
		}
		port->setText(wide(server.attr("Port", "2780")));
		tls->setChecked(server.attr("TLS") == "1");
		updateTls();
		cert->setText(wide(server.attr("Certificate", "certs/cacert.pem")));
		key->setText(wide(server.attr("PrivateKey", "certs/privkey.pem")));
		bool first = store.json("users.txt").empty();
		adminInfo->setText(first ? L"First administrator    •    Clear the nickname to skip account creation." :
			L"Accounts already exist. Use Accounts to edit them.");
		admin->setText(first ? L"admin" : L"");
		level->setText(first ? L"10" : L"");
		password->setText(L"");
		repeat->setText(L"");
		for(auto input : {admin, level, password, repeat}) input->setEnabled(first);
	};
	page.collect = [=] {
		Changes changes;
		Xml core(store.read(coreName));
		bool existing = store.exists(coreName);
		require(core.name() == "ADCHubPlusPlus", "Check the root element of adchpp.xml.");
		syncIdentity(changes, core, value(name), value(description));
		auto server = core.ensure("Servers").ensure("Server");
		auto oldAddress = advertised(server);
		server.setAttr("Port", value(port));
		if(!existing) require(!value(bind4).empty() || !value(bind6).empty(), "Set an IPv4 or IPv6 bind address.");
		if(!value(bind4).empty() || !value(bind6).empty()) server.setAttr("BindAddress", "");
		setAddresses(server, bind4, bind6, host4, host6);
		server.setAttr("TLS", tls->getChecked() ? "1" : "");
		if(tls->getChecked()) {
			server.setAttr("Certificate", value(cert));
			server.setAttr("PrivateKey", value(key));
			if(server.attr("TrustedPath").empty()) server.setAttr("TrustedPath", "certs/trusted/");
			for(auto path : {value(cert), value(key)})
				require(fs::is_regular_file(program / fs::u8path(path)), "Cannot find the selected TLS certificate or key.");
		}
		auto settings = changes.count(settingsName) ? parseJson(changes.at(settingsName), settingsName) : store.json(settingsName);
		if(!store.exists(settingsName)) settings["passinlist"] = 0;
		auto address = advertised(server);
		if(address != oldAddress || !existing) {
			if(address.empty()) {
				if(!oldAddress.empty() && settings.value("address", "") == oldAddress) settings.erase("address");
			} else settings["address"] = address;
		}
		if(!store.exists(settingsName) || settings != store.json(settingsName))
			changes[settingsName] = settings.dump(2) + "\n";
		if(!existing) {
			for(auto& [file, contents] : catalog().at("xml").items())
				if(file != coreName && !store.exists(file)) changes[file] = contents.get<string>();
		}
		if(!value(admin).empty() || !value(password).empty() || !value(repeat).empty()) {
			require(store.json("users.txt").empty(), "Use Accounts to edit registered users.");
			require(!core.select("Plugins/Plugin[.='Script']").empty(), "Enable the Script plugin before creating an account.");
			Xml script(store.read("Script.xml"));
			require(!script.select("Engine/Script[.='access.lua']").empty(), "Add access.lua to Script.xml before creating an account.");
			if(!store.exists("Script.xml")) changes["Script.xml"] = store.read("Script.xml");
			require(!value(password).empty() && value(repeat) == value(password), "Enter matching administrator passwords.");
			int adminLevel = integer(value(level), "Administrator level", settings.value("oplevel", 3));
			Json user = {{"nick", value(admin)}, {"password", value(password)}, {"level", adminLevel},
				{"regby", value(admin)}, {"regtime", std::time(nullptr)}};
			changes["users.txt"] = Json::array({user}).dump(2) + "\n";
		}
		changes[coreName] = core.serialize();
		return changes;
	};
}

void Manager::corePage() {
	auto g = page(Core, {28, 28, 28, 28, 30, 28, 28, 28, 28, 28, 28, 28, 0}, {236, 0});
	label(g, 0, 0, L"Hub name");
	auto name = edit(g, 0, 1);
	label(g, 1, 0, L"Description");
	auto description = edit(g, 1, 1);
	auto logging = check(g, 2, 0, L"Write the hub log");
	label(g, 2, 1, L"Relative log paths start in the configuration folder.");
	label(g, 3, 0, L"Log file");
	auto log = edit(g, 3, 1);
	label(g, 4, 0, L"Connection limits", 2, true);
	struct Field { const char* key; const wchar_t* caption; };
	const Field fields[] = {
		{"MaxCommandSize", L"Maximum command size (bytes)"}, {"BufferSize", L"Initial buffer (bytes)"},
		{"MaxBufferSize", L"Maximum buffer (bytes)"}, {"OverflowTimeout", L"Overflow timeout (ms)"},
		{"OverflowLimit", L"Overflow limit (%)"}, {"DisconnectTimeout", L"Disconnect timeout (ms)"},
		{"LogTimeout", L"Login timeout (ms)"}
	};
	std::map<string, TextBox*> inputs;
	int row = 5;
	for(auto& field : fields) {
		label(g, row, 0, field.caption);
		inputs[field.key] = edit(g, row++, 1);
	}
	label(g, 12, 0, L"Use Lua settings to edit the owner, topic, public address, access levels and guard limits.", 2);
	pages[Core].load = [=] {
		Xml core(store.read(coreName));
		Xml defaults(catalog().at("xml").at(coreName).get<string>());
		auto settings = store.json(settingsName);
		name->setText(wide(effective(core, settings, "name")));
		description->setText(wide(effective(core, settings, "description")));
		logging->setChecked(core.setting("Log", "1") == "1");
		log->setText(wide(core.setting("LogFile", defaults.setting("LogFile"))));
		for(auto& [key, input] : inputs) input->setText(wide(core.setting(key, defaults.setting(key))));
	};
	pages[Core].collect = [=] {
		Xml core(store.read(coreName));
		Changes changes;
		syncIdentity(changes, core, value(name), value(description));
		core.setSetting("Log", logging->getChecked() ? "1" : "0");
		core.setSetting("LogFile", value(log));
		for(auto& [key, input] : inputs) core.setSetting(key, value(input));
		changes[coreName] = core.serialize();
		return changes;
	};
}

void Manager::listenerPage() {
	auto g = page(Listeners, {28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 0}, {148, 124, 0, 104, 0});
	g->setSpacing(6);
	auto choices = list(Listeners, 0, 12);
	std::map<string, TextBox*> inputs;
	auto field = [&](int row, int column, const wchar_t* caption, const string& key, int span = 1) {
		label(g, row, column, caption);
		inputs[key] = edit(g, row, column + 1, span);
	};
	field(0, 1, L"Port", "Port");
	auto bind4 = combo(g, 1, 2, true);
	auto bind6 = combo(g, 2, 2, true);
	auto host4 = combo(g, 1, 4, true);
	auto host6 = combo(g, 2, 4, true);
	label(g, 1, 1, L"Bind IPv4");
	label(g, 2, 1, L"Bind IPv6");
	label(g, 1, 3, L"Host IPv4");
	label(g, 2, 3, L"Host IPv6");
	field(3, 1, L"Legacy bind", "BindAddress", 3);
	auto legacy = inputs.at("BindAddress");
	legacy->setCue(L"Used only when both family-specific bind addresses are blank");
	button(g, 0, 3, L"Use local IPs", [=] { suggest(bind4, bind6, host4, host6); legacy->setText(L""); }, 2);
	auto tls = check(g, 4, 1, L"Enable TLS", 2);
	label(g, 4, 3, L"2 = TLS 1.2, 3 = TLS 1.3", 2);
	field(5, 1, L"Certificate", "Certificate", 3);
	field(6, 1, L"Private key", "PrivateKey", 3);
	field(7, 1, L"Trusted path", "TrustedPath", 3);
	field(8, 1, L"DH parameters", "DHParams", 3);
	field(9, 1, L"Minimum version", "MinVersion");
	field(9, 3, L"Security level", "SecurityLevel");
	field(10, 1, L"TLS 1.3 ciphers", "CipherSuites1_3", 3);
	field(11, 1, L"TLS 1.2 ciphers", "CipherSuites1_2", 3);
	field(12, 1, L"Groups", "Groups", 3);
	label(g, 13, 1, L"Blank cipher and group fields use the hub defaults. HBRI needs both address families on the same port.", 4);
	auto remove = button(g, 12, 0, L"Remove listener", [this] {
		Xml core(store.read(coreName));
		auto servers = core.select("Servers/Server");
		require(servers.size() > 1, "Keep at least one listener.");
		if(confirm(L"Remove this listener and discard any edits to it?")) {
			servers.at(selected).remove();
			commit({{coreName, core.serialize()}}, 0);
		}
	});
	pages[Listeners].load = [=] {
		Xml core(store.read(coreName));
		auto servers = core.select("Servers/Server");
		vector<string> names;
		for(auto& item : servers)
			names.push_back(std::to_string(names.size() + 1) + "    " + item.attr("Port") +
				(item.attr("TLS") == "1" ? "    TLS" : ""));
		names.push_back("+ New listener");
		select(choices, names);
		bool add = selected == static_cast<int>(servers.size());
		auto server = add ? Xml("<Server Port=\"2780\" BindAddress4=\"127.0.0.1\"/>") : servers.at(selected);
		remove->setEnabled(!add);
		addresses(bind4, bind6, host4, host6);
		loadAddresses(server, bind4, bind6, host4, host6);
		for(auto& [key, input] : inputs)
			input->setText(wide(server.attr(key, key == "MinVersion" ? "2" : key == "SecurityLevel" ? "1" : "")));
		tls->setChecked(server.attr("TLS") == "1");
	};
	pages[Listeners].collect = [=] {
		Xml core(store.read(coreName));
		auto servers = core.select("Servers/Server");
		auto server = selected == static_cast<int>(servers.size()) ? core.ensure("Servers").append("Server") : servers.at(selected);
		for(auto& [key, input] : inputs) server.setAttr(key, value(input));
		server.setAttr("TLS", tls->getChecked() ? "1" : "");
		setAddresses(server, bind4, bind6, host4, host6);
		return Changes{{coreName, core.serialize()}};
	};
}

} // namespace manager
