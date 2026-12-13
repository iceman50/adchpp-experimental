// Copyright (C) 2026 iceman50. GPL-3.0-or-later.
#include "Manager.h"
#include <ctime>

namespace manager {
namespace {
constexpr auto usersFile = "users.txt";
constexpr const char* policies[] = {"settings.txt", "fl_settings.txt", "li_settings.txt", "en_settings.txt"};

string accountLabel(const Json& user) {
	return user.value("nick", user.value("cid", "(no identity)")) + "    •    " +
		(user.contains("level") ? user.at("level").dump() : "?");
}

Json metadata(Json user) {
	for(auto field : {"nick", "password", "level", "cid"}) user.erase(field);
	return user;
}
}

void Manager::accountsPage() {
	auto g = page(Accounts, {28, 28, 28, 28, 28, 28, 28, 0, 48}, {210, 134, 0});
	label(g, 0, 0, L"Nickname and level", 1, true);
	auto choices = list(Accounts, 1, 7);
	label(g, 0, 1, L"Nickname");
	auto nick = edit(g, 0, 2);
	label(g, 1, 1, L"Access level");
	auto level = edit(g, 1, 2);
	label(g, 2, 1, L"Client ID (CID)");
	auto cid = edit(g, 2, 2);
	cid->setCue(L"Optional for nickname registrations");
	label(g, 3, 1, L"New password");
	auto password = edit(g, 3, 2, 1, ES_PASSWORD);
	label(g, 4, 1, L"Repeat password");
	auto repeat = edit(g, 4, 2, 1, ES_PASSWORD);
	label(g, 5, 1, L"Leave both password fields blank to keep the current password.", 2);
	label(g, 6, 1, L"Other account fields (JSON)", 2, true);
	auto extra = edit(g, 7, 1, 2, multiline);
	useMonospace(extra);
	auto remove = button(g, 8, 0, L"Delete account...", [this] {
		auto users = store.json(usersFile);
		if(!confirm(L"Delete the account " + wide(accountLabel(users.at(selected))) + L" and discard any changes to it?")) return;
		users.erase(selected);
		commit({{usersFile, users.dump(2) + "\n"}}, 0);
	});
	label(g, 8, 1, L"Script and access.lua handle registration. Protect users.txt because it contains account passwords.", 2);
	pages[Accounts].load = [=] {
		auto users = store.json(usersFile);
		vector<string> names;
		for(auto& user : users) names.push_back(accountLabel(user));
		names.push_back("+ New account");
		select(choices, names);
		bool add = selected == static_cast<int>(users.size());
		auto user = add ? Json{{"level", 1}} : users.at(selected);
		nick->setText(wide(user.value("nick", "")));
		level->setText(wide(user.contains("level") ? user.at("level").dump() : ""));
		cid->setText(wide(user.value("cid", "")));
		for(auto input : {password, repeat}) input->setText(L"");
		extra->setText(windowsLines(metadata(user).dump(2)));
		remove->setEnabled(!add);
	};
	pages[Accounts].collect = [=] {
		auto users = store.json(usersFile);
		bool add = selected == static_cast<int>(users.size());
		auto user = parseJson(value(extra), "Other account fields");
		require(user.is_object() && user == metadata(user), "Use the main fields for nickname, password, level and CID.");
		user["level"] = integer(value(level), "Access level", 1);
		if(!value(nick).empty()) user["nick"] = value(nick);
		if(!value(cid).empty()) user["cid"] = value(cid);
		require(value(password) == value(repeat), "The two passwords do not match.");
		if(add || !value(password).empty()) {
			require(!value(password).empty(), "Enter a password for the new account.");
			user["password"] = value(password);
		} else user["password"] = users.at(selected).value("password", "");
		if(add) {
			if(!user.contains("regby")) user["regby"] = "ADCH++ Manager";
			if(!user.contains("regtime")) user["regtime"] = std::time(nullptr);
			users.push_back(user);
		} else users[selected] = user;
		return Changes{{usersFile, users.dump(2) + "\n"}};
	};
}

void Manager::policyPage() {
	auto g = page(Policy, {30, 30, 82, 54, 28, 28, 28, 0}, {230, 0});
	auto group = combo(g, 0, 0, false, 2);
	for(auto caption : {L"Access, bot and history    •    settings.txt", L"Flood protection    •    fl_settings.txt",
		L"Limits    •    li_settings.txt", L"Entity tracking    •    en_settings.txt"}) group->addValue(caption);
	group->setSelected(0);
	auto choices = list(Policy, 1, 7);
	auto name = label(g, 1, 1, L"", 1, true);
	auto help = label(g, 2, 1, L"");
	auto initial = label(g, 3, 1, L"");
	auto type = label(g, 4, 1, L"", 1, true);
	auto input = edit(g, 5, 1);
	auto reset = check(g, 6, 1, L"Remove this override and use the script default");
	reset->onClicked([=] { input->setEnabled(!reset->getChecked()); });
	label(g, 7, 1, L"Only the selected option is changed. The corresponding script must be enabled in Script.xml.", 1);
	auto current = std::make_shared<int>(0);
	group->onSelectionChanged([this, group, current] {
		int next = group->getSelected();
		if(next < 0 || next == *current || loading) return;
		if(!leave()) group->setSelected(*current);
		else {
			*current = next;
			open(Policy);
		}
	});
	pages[Policy].load = [=] {
		string file = policies[*current];
		auto settings = store.json(file);
		const auto& options = catalog().at("lua").at(file);
		vector<string> names;
		for(auto& [key, _] : options.items()) names.push_back(key);
		for(auto& [key, _] : settings.items()) if(!options.contains(key)) names.push_back(key);
		select(choices, names);
		auto key = names.at(selected);
		auto info = options.value(key, Json::object());
		name->setText(wide(key));
		help->setText(wide(info.value("help", "Custom script option.")));
		auto fallback = info.value("default", "");
		bool numeric = info.value("numeric", false);
		bool raw = !options.contains(key) && !settings.at(key).is_string();
		if(key == "name" || key == "description") {
			Xml core(store.read("adchpp.xml"));
			fallback = core.setting(key == "name" ? "HubName" : "Description");
		} else if(key == "botcid" || key == "address") fallback = "Chosen by the script at startup";
		else if(fallback.find("access.settings.oplevel") == 0) fallback = "Operator level minus one";
		initial->setText(fallback.empty() ? L"" : L"Default    " + wide(fallback));
		type->setText(raw ? L"JSON value" : numeric ? L"Number" : L"Text");
		input->setText(L"");
		input->setCue(L"Using the default");
		if(settings.contains(key)) {
			auto& val = settings.at(key);
			input->setText(wide(val.is_string() ? val.get<string>() : val.dump()));
		} else if(numeric && fallback.find_first_not_of("0123456789.-") == string::npos) {
			input->setText(wide(fallback));
		} else if(!fallback.empty() && fallback.front() == '"') {
			input->setText(wide(parseJson(fallback, key).get<string>()));
		} else if(key == "name" || key == "description") input->setText(wide(fallback));
		reset->setChecked(false);
		input->setEnabled(true);
	};
	pages[Policy].collect = [=] {
		string file = policies[*current];
		auto key = utf8(choices->getValue(selected));
		auto settings = store.json(file);
		const auto& options = catalog().at("lua").at(file);
		if(reset->getChecked()) settings.erase(key);
		else if(options.contains(key) ? options.at(key).at("numeric").get<bool>() : !settings.at(key).is_string())
			settings[key] = parseJson(value(input), key);
		else settings[key] = value(input);
		return Changes{{file, settings.dump(2) + "\n"}};
	};
}

void Manager::filesPage() {
	auto g = page(Files, {28, 0, 48}, {188, 0});
	auto choices = list(Files, 0, 3);
	auto title = label(g, 0, 1, L"", 1, true);
	auto body = edit(g, 1, 1, 1, multiline);
	label(g, 2, 1, L"Texts are shown by texts.lua. Edit individual plugin files under Plugin XML and registrations under Accounts.");
	pages[Files].load = [=] {
		auto files = store.files(false);
		select(choices, files);
		auto file = files.at(selected);
		auto text = store.read(file);
		if(!store.exists(file) && catalog().at("lua").contains(file)) text = "{}\n";
		title->setText(wide(file) + (store.exists(file) ? L"" : L"    •    New file"));
		body->setText(windowsLines(text));
	};
	pages[Files].collect = [=] {
		auto file = utf8(choices->getValue(selected));
		auto text = value(body);
		// Empty files cause aio.lua to restore a stale .tmp backup.
		if(text.empty() && (file == "motd.txt" || file == "rules.txt" || file == "about.txt")) text = "\n";
		return Changes{{file, text}};
	};
}

} // namespace manager
