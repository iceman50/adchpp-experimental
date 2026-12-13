// Copyright (C) 2026 iceman50. GPL-3.0-or-later.
#include "Manager.h"
#include <dwt/Appearance.h>
#include <dwt/widgets/FolderDialog.h>
#include <dwt/widgets/MessageBox.h>
#include <dwt/util/TabNavigation.h>
#include <dwt/resources/Icon.h>
#include <cstdlib>

namespace manager {
namespace {
using dwt::GridInfo;
using dwt::Appearance;
using Dialog = dwt::MessageBox;
constexpr auto title = L"ADCH++ Manager";
constexpr const wchar_t* sections[] = {
	L"Initial setup", L"Hub settings", L"Listeners and TLS", L"Plugins", L"Plugin XML",
	L"Accounts", L"Lua settings", L"MOTD and files", L"Live console"
};

struct Theme {
	const wchar_t* label;
	const wchar_t* key;
	Appearance::Mode mode;
	Appearance::Rendering rendering;
};
constexpr Theme themes[] = {
	{L"Native Dark Mode", L"NativeDark", Appearance::Mode::Dark, Appearance::Rendering::NativeDark},
	{L"Dark Mode", L"Dark", Appearance::Mode::Dark, Appearance::Rendering::Automatic},
	{L"Light Mode", L"Light", Appearance::Mode::Light, Appearance::Rendering::Automatic}
};

// Appearance belongs to the Windows user, independently of the selected hub.
fs::path preferencesFile() {
	auto local = _wgetenv(L"LOCALAPPDATA");
	if(!local || !fs::path(local).is_absolute()) return {};
	return fs::path(local) / L"ADCH++" / L"Manager.ini";
}

int initialTheme() {
	auto path = preferencesFile();
	wchar_t value[32]{};
	if(!path.empty())
		GetPrivateProfileStringW(L"Appearance", L"Theme", L"", value, std::size(value), path.c_str());
	for(size_t i = 0; i < std::size(themes); ++i)
		if(!_wcsicmp(value, themes[i].key)) return static_cast<int>(i);
	return dwt::Application::instance().getAppearance().isSystemDark() ? 0 : 2;
}

void applyTheme(const Theme& theme) {
	dwt::Application::instance().getAppearance().configure(
		theme.mode, Appearance::defaultPalette(), theme.rendering);
}

bool saveTheme(const Theme& theme) {
	auto path = preferencesFile();
	if(path.empty()) return false;
	std::error_code error;
	fs::create_directories(path.parent_path(), error);
	return !error && WritePrivateProfileStringW(L"Appearance", L"Theme", theme.key, path.c_str());
}

GridInfo track(int size) {
	return GridInfo(size, size ? GridInfo::STATIC : GridInfo::FILL, GridInfo::STRETCH);
}

template<class Seed>
auto place(Grid* grid, int row, int col, const Seed& seed, int span = 1, int height = 1) {
	auto child = grid->addChild(seed);
	grid->setWidget(child, row, col, height, span);
	child->setVisible(true);
	return child;
}

void layout(Grid* grid, std::initializer_list<int> rows, std::initializer_list<int> cols) {
	grid->setSpacing(8);
	int n = 0;
	for(int size : rows) grid->row(n++) = track(size);
	n = 0;
	for(int size : cols) grid->column(n++) = track(size);
}
}

Grid* Manager::nested(Grid* grid, int row, int col, std::initializer_list<int> rows,
	std::initializer_list<int> cols, int span, int height) {
	auto child = place(grid, row, col, Grid::Seed(rows.size(), cols.size()), span, height);
	layout(child, rows, cols);
	return child;
}

Grid* Manager::page(Section id, std::initializer_list<int> rows, std::initializer_list<int> cols) {
	auto grid = pages[id].grid;
	for(auto size : rows) grid->addRow(track(size));
	for(auto size : cols) grid->addColumn(track(size));
	grid->setSpacing(8);
	return grid;
}

Label* Manager::label(Grid* g, int row, int col, const wstring& caption, int span, bool bold) {
	Label::Seed seed(caption);
	seed.style |= SS_NOPREFIX;
	if(g->row(row).size && g->row(row).size <= 34) seed.style |= SS_CENTERIMAGE | SS_ENDELLIPSIS;
	auto child = place(g, row, col, seed, span);
	if(bold) child->setFont(child->getFont()->makeBold());
	return child;
}

Button* Manager::button(Grid* g, int row, int col, const wstring& caption, Action action, int span) {
	auto child = place(g, row, col, Button::Seed(caption), span);
	child->onClicked([this, action] { attempt(action); });
	return child;
}

TextBox* Manager::edit(Grid* g, int row, int col, int span, DWORD style, bool watch) {
	TextBox::Seed seed;
	seed.style |= style | ES_AUTOHSCROLL;
	auto child = place(g, row, col, seed, span);
	child->setTextLimit(style & ES_MULTILINE ? 128 * 1024 * 1024 : 65535);
	if(watch) child->onUpdated([this] { changed(); });
	return child;
}

ComboBox* Manager::combo(Grid* g, int row, int col, bool editable, int span) {
	ComboBox::Seed seed;
	if(!editable) seed.style = (seed.style & ~CBS_DROPDOWN) | CBS_DROPDOWNLIST;
	auto child = place(g, row, col, seed, span);
	if(editable) {
		child->onSelectionChanged([this] { changed(); });
		child->onRaw([this](WPARAM, LPARAM) -> LRESULT { changed(); return 0; },
			dwt::Message(WM_COMMAND, CBN_EDITCHANGE));
	}
	return child;
}

CheckBox* Manager::check(Grid* g, int row, int col, const wstring& caption, int span) {
	auto child = place(g, row, col, CheckBox::Seed(caption), span);
	child->onClicked([this] { changed(); });
	return child;
}

ListBox* Manager::list(Section id, int row, int height) {
	auto& p = pages[id];
	p.list = place(p.grid, row, 0, ListBox::Seed(), 1, height);
	p.list->onSelectionChanged([this, id] {
		auto choices = pages[id].list;
		int next = choices->getSelected();
		if(loading || next < 0 || next == selected) return;
		if(!leave()) choices->setSelected(selected);
		else open(id, next);
	});
	return p.list;
}

void Manager::select(ListBox* list, const vector<string>& names) {
	list->clear();
	for(auto& name : names) list->addValue(wide(name));
	selected = std::clamp(selected, 0, std::max(0, static_cast<int>(names.size()) - 1));
	list->setSelected(selected);
}

Manager::Manager(fs::path program, fs::path folder) : program(std::move(program)), store(std::move(folder)) {
	auto selectedTheme = initialTheme();
	applyTheme(themes[selectedTheme]);
	Window::Seed seed(title);
	seed.location = dwt::Rectangle(0, 0, 1080, 728);
	window = dwt::WidgetCreator<Window>::create(seed);
	window->setSmallIcon(new dwt::Icon(1, window->scale(dwt::Point(16, 16))));
	window->setLargeIcon(new dwt::Icon(1, window->scale(dwt::Point(32, 32))));
	window->resize(window->scale(seed.location));
	window->centerWindow();
	window->onRaw([this](WPARAM, LPARAM param) -> LRESULT {
		auto bounds = reinterpret_cast<MINMAXINFO*>(param);
		bounds->ptMinTrackSize = {window->scale(930), window->scale(684)};
		return 0;
	}, dwt::Message(WM_GETMINMAXINFO));

	auto root = window->addChild(Grid::Seed(4, 2));
	layout(root, {32, 34, 0, 34}, {166, 0});
	root->setSpacing(12);
	label(root, 0, 0, L"Configuration folder", 1, true);
	auto top = nested(root, 0, 1, {0}, {0, 110});
	directory = edit(top, 0, 0, 1, ES_READONLY, false);
	browse = button(top, 0, 1, L"Browse...", [this] {
		wstring folder = store.dir.wstring();
		if(!dwt::FolderDialog(window).setTitle(L"Choose the ADCH++ configuration folder").open(folder) || !leave()) return;
		store = Store(fs::absolute(fs::path(folder)).lexically_normal());
		console->setText(L"");
		open(Setup);
	});
	auto nav = nested(root, 1, 0, {36, 36, 36, 36, 36, 36, 36, 36, 36, 0, 22, 28}, {0}, 1, 2);
	auto banner = nested(root, 1, 1, {34}, {0, 306});
	heading = label(banner, 0, 0, L"", 1, true);
	runState = label(banner, 0, 1, L"", 1, true);
	auto font = heading->getFont()->getLogFont();
	font.lfHeight = -window->scale(22);
	heading->setFont(new dwt::Font(font));
	for(int i = 0; i < Count; ++i) {
		auto section = static_cast<Section>(i);
		auto& p = pages[i];
		p.tab = button(nav, i, 0, sections[i], [this, section] {
			if(section != active && leave()) open(section);
		});
		p.grid = root->addChild(Grid::Seed(0, 0));
		root->setWidget(p.grid, 2, 1);
	}
	label(nav, Count + 1, 0, L"Theme", 1, true);
	auto theme = combo(nav, Count + 2, 0, false);
	for(auto& choice : themes) theme->addValue(choice.label);
	theme->setSelected(selectedTheme);
	theme->onSelectionChanged([this, theme] {
		int index = theme->getSelected();
		if(index < 0 || index >= static_cast<int>(std::size(themes))) return;
		attempt([=] {
			applyTheme(themes[index]);
			if(!saveTheme(themes[index]))
				status->setText(L"Theme applied for this session. Could not save the preference in Local AppData.");
		});
	});
	button(root, 3, 0, L"Reload from disk", [this] { if(leave()) open(active, selected); });
	auto footer = nested(root, 3, 1, {0}, {0, 150});
	status = label(footer, 0, 0, L"");
	save = button(footer, 0, 1, L"Save changes", [this] {
		if(hub.managed()) {
			if(confirm(L"Disconnect clients and stop the hub? You can save your edits once it stops.")) hub.stop();
			return;
		}
		if(loaded && pages[active].collect) commit(pages[active].collect(), selected);
	});
	setupPage();
	corePage();
	listenerPage();
	pluginsPage();
	xmlPage();
	accountsPage();
	policyPage();
	filesPage();
	consolePage();
	root->setVisible(true);
	auto resize = [this, root] { auto pad = -window->scale(16); root->resize(window->getContentRect().inflate(pad, pad)); };
	window->onContentLayout(resize);
	resize();
	dwt::enableTabNavigation(window);
	window->onClosing([this] {
		if(closing) return !hub.managed();
		if(!leave()) return false;
		if(!hub.managed()) return true;
		if(!hub.stopping() && !confirm(L"Stop the managed hub and close ADCH++ Manager?")) return false;
		closing = true;
		window->setEnabled(false);
		hub.stop();
		return false;
	});
	window->onDestroy([] { PostQuitMessage(0); });
	window->setTimer([this] {
		attempt([this] { tick(); });
		return true;
	}, 150);
	open(Setup);
}

void Manager::changed() {
	if(!loading && !dirty && active != Console) {
		dirty = true;
		status->setText(L"Unsaved changes on this page.");
	}
}

void Manager::attempt(const Action& action) {
	try {
		action();
	} catch(const std::exception& e) {
		Dialog(window).show(wide(e.what()), title, Dialog::BOX_OK, Dialog::BOX_ICONSTOP);
	}
}

bool Manager::confirm(const wstring& question) {
	return Dialog(window).show(question, title, Dialog::BOX_YESNO, Dialog::BOX_ICONQUESTION) == Dialog::RETBOX_YES;
}

bool Manager::leave() {
	return !dirty || confirm(L"Discard the unsaved changes on this page?");
}

void Manager::open(Section section, int index) {
	loading = true;
	dirty = loaded = false;
	store.reload();
	active = section;
	selected = index;
	auto& p = pages[section];
	for(auto& item : pages) {
		item.grid->setVisible(&item == &p);
		item.tab->setFont(&item == &p ? status->getFont()->makeBold() : status->getFont());
	}
	directory->setText(store.dir.wstring());
	heading->setText(sections[section]);
	hub.detect(program, store.dir, true);
	status->setText(L"");
	save->setVisible(section != Console);
	attempt([&] {
		p.load();
		loaded = true;
	});
	updateHubControls();
	if(!loaded) status->setText(L"Could not load. Check this file and reload.");
	p.grid->layout();
	loading = false;
}

void Manager::commit(const Changes& changes, int index) {
	hub.detect(program, store.dir, true);
	require(!hub.running(), "Stop the hub or service before saving.");
	require(loaded, "Reload the page before saving.");
	store.save(changes);
	open(active, index);
	if(loaded) status->setText(L"Saved. Start the hub to use the new configuration.");
}

void Manager::consolePage() {
	auto g = page(Console, {32, 28, 0}, {122, 122, 0, 110});
	start = button(g, 0, 0, L"Start hub", [this] {
		hub.start(program, store.dir);
		console->setText(L"");
		tick();
	});
	stop = button(g, 0, 1, L"Stop hub", [this] {
		if(confirm(L"Disconnect clients and stop the managed hub?")) hub.stop();
	});
	follow = check(g, 0, 2, L"Scroll with output");
	follow->setChecked();
	button(g, 0, 3, L"Clear view", [this] { console->setText(L""); });
	hubStatus = label(g, 1, 0, L"", 4, true);
	console = edit(g, 2, 0, 4, multiline | ES_READONLY, false);
	useMonospace(console);
	pages[Console].load = [this] {
		if(!hub.managed()) {
			console->setText(L"");
			Xml core(store.read("adchpp.xml"));
			hub.follow(store.dir, core.setting("Log", "1") == "1" ? core.setting("LogFile", "logs/adchpp%Y%m.log") : "");
		}
		tick();
	};
}

void Manager::updateHubControls() {
	runState->setText(hub.state());
	bool external = hub.running() && !hub.managed();
	start->setEnabled(!hub.running());
	stop->setEnabled(hub.managed() && !hub.stopping());
	browse->setEnabled(!hub.managed());
	save->setText(hub.managed() ? L"Stop to save..." : active == Setup ? L"Save setup" : L"Save changes");
	save->setEnabled(loaded && !hub.stopping() && !external);
	if(loading && !status->getText().empty()) return; // Keep diagnostics from the page loader.
	if(external)
		status->setText(L"Stop adchppd.exe in its own console or Windows Services before saving.");
	else if(active == Console)
		status->setText(L"Start and stop control only the hub launched here.");
	else if(hub.managed())
		status->setText(L"The hub is running. Stop it before saving.");
	else if(dirty)
		status->setText(L"Hub stopped. Review your edits and save.");
	else
		status->setText(L"Changes take effect at startup.");
}

void Manager::tick() {
	hub.detect(program, store.dir);
	auto data = hub.managed() || active == Console ? hub.poll() : wstring();
	if(runState->getText() != hub.state()) updateHubControls();
	if(closing && !hub.managed()) {
		window->close(true);
		return;
	}
	if(!hub.managed() && active != Console && data.empty()) return;
	if(!data.empty()) {
		auto position = console->getCaretPosRange();
		int first = console->getFirstVisibleLine();
		if(console->length() + data.size() > 512 * 1024) {
			console->setSelection(0, 128 * 1024);
			console->replaceSelection(L"", false);
		}
		console->setSelection(console->length());
		console->replaceSelection(data, false);
		if(follow->getChecked()) console->scrollToBottom();
		else {
			console->setSelection(position.first, position.second);
			console->sendMessage(EM_LINESCROLL, 0, first - console->getFirstVisibleLine());
		}
	}
	auto info = hub.status();
	if(hubStatus->getText() != info) hubStatus->setText(info);
}

} // namespace manager

int dwtMain(dwt::Application& app) {
	using namespace manager;
	try {
		int count = 0;
		auto args = CommandLineToArgvW(GetCommandLineW(), &count);
		require(args != nullptr, "Cannot read the command line.");
		std::unique_ptr<void, decltype(&LocalFree)> cleanup(args, LocalFree);
		wchar_t exe[32768];
		require(GetModuleFileNameW(nullptr, exe, 32768) != 0, "Cannot locate the manager.");
		auto program = fs::path(exe).parent_path();
		auto config = program / "config";
		if(count == 3 && wstring(args[1]) == L"-c" && *args[2]) config = fs::absolute(args[2]).lexically_normal();
		else require(count == 1, "Usage: adchpp-manager.exe [-c configuration-folder]");
		LOGFONT font{};
		font.lfHeight = -14;
		font.lfQuality = CLEARTYPE_QUALITY;
		lstrcpyW(font.lfFaceName, L"Segoe UI");
		app.getAppearance().setFont(new dwt::Font(font), 96);
		Manager manager(program, config);
		manager.window->setVisible(true);
		app.run();
		return 0;
	} catch(const std::exception& e) {
		MessageBoxW(nullptr, wide(e.what()).c_str(), L"ADCH++ Manager", MB_OK | MB_ICONERROR);
		return 1;
	}
}
