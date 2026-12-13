// Copyright (C) 2026 iceman50. GPL-3.0-or-later.
#include "Manager.h"
#include <set>

namespace manager {
namespace {

// The plugin resolves names at startup. Check literals locally without
// blocking the editor on DNS or assuming that an external proxy is a mistake.
wstring callbackHint(const Xml& settings, const Xml& core, const vector<string>& local) {
	auto port = settings.attr("Port");
	auto host = settings.attr("Address6");
	bool inherit = host.empty();
	if(inherit) {
		if(port.empty()) return L"Set Port to the shared IPv4 and IPv6 port. A blank Address6 uses the listener's HubAddress6.";
		for(auto& server : core.select("Servers/Server")) {
			if(server.attr("Port") != port) continue;
			if(server.attr("BindAddress6").empty() && !server.attr("BindAddress4").empty()) continue;
			auto address = server.attr("HubAddress6");
			if(address.empty()) continue;
			if(!host.empty() && host != address)
				return L"Listeners on this port have conflicting HubAddress6 values. Check Listeners and TLS.";
			host = address;
		}
		if(host.empty()) return L"No HubAddress6 found for this port. Set Address6 here or check Listeners and TLS.";
	}
	wstring source = inherit ? L"adchpp.xml HubAddress6" : L"HBRI.xml Address6";
	auto address = canonicalIPv6(host);
	if(address.empty()) {
		if(host.find_first_of(":/\\[]% \t\r\n") != string::npos)
			return L"Enter a plain IPv6 address without brackets, a port or a scope ID, or use a DNS name.";
		return source + L" uses a DNS name. The hub looks up the IPv6 address at startup.";
	}
	auto hint = source + L"    " + wide(address) + L"\r\n";
	if(address == "::1") return hint + L"Loopback works only for clients on this PC.";
	if(std::find(local.begin(), local.end(), address) == local.end())
		return hint + L"Check this address. It isn't a preferred, non-temporary IPv6 address on this PC.";
	return hint + L"This address matches a preferred IPv6 address on this PC.";
}

}

void Manager::pluginsPage() {
	auto g = page(Plugins, {28, 28, 28, 28, 28, 28, 0, 50}, {150, 0, 134});
	label(g, 0, 0, L"Plugin folder");
	auto path = edit(g, 0, 1);
	path->setCue(L"Default to the program folder");
	auto names = combo(g, 1, 1, true);
	auto order = g->addChild(ListBox::Seed());
	g->setWidget(order, 3, 0, 4, 2);
	order->setVisible(true);
	auto scan = [=] {
		auto directory = program / fs::u8path(value(path));
		std::set<string, IgnoreCase> found = {"Script", "Bloom", "BBS0", "RTF0", "HBRI"};
		std::set<string, IgnoreCase> support = {"adchpp", "alua", "lfs", "luadchpp", "luadchppbloom"};
		if(fs::is_directory(directory)) {
			for(auto& file : fs::directory_iterator(directory)) {
				auto stem = file.path().stem().u8string();
				if(file.is_regular_file() && !_stricmp(file.path().extension().u8string().c_str(), ".dll") &&
					!support.count(stem)) found.insert(stem);
			}
		}
		names->clear();
		for(auto& name : found) names->addValue(wide(name));
		names->getTextBox()->setCue(L"Select or enter a plugin name without .dll");
	};
	button(g, 0, 2, L"Scan folder", scan);
	label(g, 1, 0, L"Plugin library");
	button(g, 1, 2, L"Enable", [=] {
		auto name = names->getText();
		require(!name.empty() && name.find_first_of(L"/\\:<>\"?*|") == wstring::npos &&
			_wcsicmp(fs::path(name).extension().c_str(), L".dll"), "Enter the library name without its path or .dll extension.");
		for(size_t i = 0; i < order->size(); ++i)
			require(_wcsicmp(order->getValue(i).c_str(), name.c_str()), "That plugin is already enabled.");
		order->setSelected(order->addValue(name));
		changed();
	});
	label(g, 2, 0, L"Enabled plugins in load order", 2, true);
	auto move = [=](int direction) {
		int index = order->getSelected();
		int target = index + direction;
		if(index < 0 || target < 0 || target >= static_cast<int>(order->size())) return;
		auto name = order->getValue(index);
		order->erase(index);
		if(direction) {
			order->sendMessage(LB_INSERTSTRING, target, reinterpret_cast<LPARAM>(name.c_str()));
		}
		order->setSelected(std::min(target, static_cast<int>(order->size()) - 1));
		changed();
	};
	button(g, 3, 2, L"Move up", [=] { move(-1); });
	button(g, 4, 2, L"Move down", [=] { move(1); });
	button(g, 5, 2, L"Disable", [=] { move(0); });
	label(g, 7, 0, L"Enable only trusted ADCH++ plugin DLLs. Disabling a plugin keeps its XML. Script provides accounts, commands and the MOTD.", 3);

	pages[Plugins].load = [=] {
		Xml core(store.read("adchpp.xml"));
		auto plugins = core.ensure("Plugins");
		path->setText(wide(plugins.attr("Path")));
		order->clear();
		for(auto& plugin : plugins.select("Plugin")) order->addValue(wide(plugin.text()));
		order->setSelected(0);
		scan();
	};
	pages[Plugins].collect = [=] {
		Xml core(store.read("adchpp.xml"));
		auto plugins = core.ensure("Plugins");
		auto folder = value(path);
		if(!folder.empty() && folder.back() != '/' && folder.back() != '\\') folder += '/';
		plugins.setAttr("Path", folder);
		auto previous = plugins.select("Plugin");
		for(auto& node : previous) node.remove();
		for(size_t i = 0; i < order->size(); ++i) {
			auto name = utf8(order->getValue(i));
			auto old = std::find_if(previous.begin(), previous.end(), [&](auto& n) { return n.text() == name; });
			if(old != previous.end()) plugins.attach(*old);
			else plugins.append("Plugin").text(name);
		}
		return Changes{{"adchpp.xml", core.serialize()}};
	};
}

void Manager::xmlPage() {
	auto g = page(PluginXml, {28, 28, 28, 28, 0, 28, 50}, {160, 0, 132});
	auto choices = list(PluginXml, 0, 7);
	auto title = label(g, 0, 1, L"", 2, true);
	auto keys = combo(g, 1, 1, false, 2);
	auto input = edit(g, 2, 1, 1, 0, false);
	auto body = edit(g, 4, 1, 2, multiline);
	useMonospace(body);
	label(g, 3, 1, L"XML source", 1, true);
	auto callback = nested(g, 5, 1, {28}, {108, 0, 132}, 2);
	label(callback, 0, 0, L"HBRI IPv6", 1, true);
	auto address = combo(callback, 0, 1, false);
	auto hint = label(g, 6, 1, L"", 2);
	struct Fields {
		vector<std::pair<string, Xml>> items;
		bool updating = false, pending = false, hbri = false;
	};
	auto state = std::make_shared<Fields>();
	auto checkAddress = [=](const Xml& doc) {
		auto settings = doc.select("Settings");
		address->clear();
		if(doc.name() != "HBRI" || settings.empty()) {
			hint->setText(L"Add the HBRI Settings element and refresh fields.");
			return;
		}
		auto local = localAddresses(6);
		address->addValue(L"Inherit HubAddress6 from listener");
		auto configured = settings.front().attr("Address6");
		auto current = canonicalIPv6(configured);
		int suggestion = configured.empty() || local.empty() ? 0 : 1;
		for(auto& ip : local) {
			int index = address->addValue(wide(ip));
			if(ip == current) suggestion = index;
		}
		address->setSelected(suggestion);
		hint->setText(callbackHint(settings.front(), Xml(store.read("adchpp.xml")), local));
	};
	auto display = [=] {
		int index = keys->getSelected();
		state->updating = true;
		input->setText(index >= 0 ? wide(state->items.at(index).second.text()) : L"");
		input->setEnabled(index >= 0);
		body->setReadOnly(false);
		state->pending = state->updating = false;
	};
	auto refresh = [=] {
		keys->clear();
		state->items.clear();
		display();
		Xml doc(value(body));
		if(state->hbri) checkAddress(doc);
		if(doc.name() == "HBRI") {
			auto settings = doc.ensure("Settings");
			if(settings.attr("TokenLifetime").empty()) settings.setAttr("TokenLifetime", "20");
		}
		doc.fields(state->items);
		for(auto& field : state->items) keys->addValue(wide(field.first));
		keys->setSelected(0);
		keys->setEnabled(true);
		display();
	};
	auto apply = [=] {
		if(!state->pending) return;
		auto& item = state->items.at(keys->getSelected()).second;
		item.text(value(input));
		state->updating = true;
		body->setText(windowsLines(item.serialize()));
		state->updating = false;
		keys->setEnabled(true);
		display();
		if(state->hbri) checkAddress(Xml(value(body)));
	};
	input->onUpdated([=] {
		if(loading || state->updating) return;
		state->pending = true;
		body->setReadOnly();
		keys->setEnabled(false);
		if(state->hbri) hint->setText(L"Update XML to check the IPv6 callback.");
		changed();
	});
	body->onUpdated([=] {
		if(loading || state->updating) return;
		keys->setEnabled(false);
		input->setEnabled(false);
		if(state->hbri) hint->setText(L"Refresh fields to check the IPv6 callback.");
	});
	keys->onSelectionChanged([=] { attempt(display); });
	button(g, 2, 2, L"Update XML", apply);
	button(g, 3, 2, L"Refresh fields", [=] { apply(); refresh(); });
	button(callback, 0, 2, L"Set Address6", [=] {
		int index = address->getSelected();
		require(index >= 0, "Refresh fields and select an IPv6 address.");
		auto chosen = index ? value(address) : string();
		apply();
		Xml doc(value(body));
		require(doc.name() == "HBRI", "Expected the HBRI root element.");
		doc.ensure("Settings").setAttr("Address6", chosen);
		body->setText(windowsLines(doc.serialize()));
		refresh();
		changed();
	});

	pages[PluginXml].load = [=] {
		auto files = store.files(true);
		select(choices, files);
		auto file = files.at(selected);
		auto text = store.read(file);
		state->hbri = !_stricmp(file.c_str(), "HBRI.xml");
		callback->setVisible(state->hbri);
		g->row(5).size = state->hbri ? 28 : 0;
		address->clear();
		hint->setText(state->hbri ? L"Refresh fields to check the IPv6 callback." :
			L"Edit a field or the XML source. Refresh fields after changing the structure. Save changes writes the selected file.");
		title->setText(wide(file) + (store.exists(file) ? L"" : L"    •    New file"));
		body->setText(windowsLines(text));
		keys->clear();
		state->items.clear();
		display();
		// Keep a broken file editable so the operator can repair it in place.
		if(!text.empty()) {
			try { refresh(); }
			catch(const std::exception&) { status->setText(L"Check the XML source and refresh fields to see the error."); }
		}
	};
	pages[PluginXml].collect = [=] {
		apply();
		return Changes{{utf8(choices->getValue(selected)), value(body)}};
	};
}

} // namespace manager
