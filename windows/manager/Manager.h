// Copyright (C) 2026 iceman50. GPL-3.0-or-later.
#pragma once

#include "Hub.h"
#include "Xml.h"
#include <dwt/Application.h>
#include <dwt/WidgetCreator.h>
#include <dwt/widgets/Window.h>
#include <dwt/widgets/Grid.h>
#include <dwt/widgets/Label.h>
#include <dwt/widgets/Button.h>
#include <dwt/widgets/CheckBox.h>
#include <dwt/widgets/TextBox.h>
#include <dwt/widgets/ListBox.h>
#include <dwt/widgets/ComboBox.h>
#include <array>

namespace manager {

using dwt::Window;
using dwt::Grid;
using dwt::Label;
using dwt::Button;
using dwt::CheckBox;
using dwt::TextBox;
using dwt::ListBox;
using dwt::ComboBox;
using Action = std::function<void()>;

class Manager {
public:
	Manager(fs::path program, fs::path folder);
	Window* window;
private:
	enum Section { Setup, Core, Listeners, Plugins, PluginXml, Accounts, Policy, Files, Console, Count };
	struct Page {
		Grid* grid = nullptr;
		Button* tab = nullptr;
		ListBox* list = nullptr;
		Action load;
		std::function<Changes()> collect;
	};
	std::array<Page, Count> pages;
	Section active = Setup;
	int selected = 0;
	bool dirty = false, loading = true, closing = false, loaded = false;
	fs::path program;
	Store store;
	Hub hub;
	Label *heading, *runState, *status, *hubStatus;
	Button *save, *browse, *start, *stop;
	TextBox *directory, *console;
	CheckBox* follow;

	void setupPage();
	void corePage();
	void listenerPage();
	void pluginsPage();
	void xmlPage();
	void accountsPage();
	void policyPage();
	void filesPage();
	void consolePage();

	void open(Section section, int index = 0);
	void commit(const Changes& changes, int index);
	void changed();
	void attempt(const Action& action);
	bool confirm(const wstring& question);
	bool leave();
	void updateHubControls();
	void tick();
	void addresses(ComboBox* bind4, ComboBox* bind6, ComboBox* host4, ComboBox* host6);
	void suggest(ComboBox* bind4, ComboBox* bind6, ComboBox* host4, ComboBox* host6);
	void syncIdentity(Changes& changes, Xml& core, const string& name, const string& description);

	Grid* page(Section id, std::initializer_list<int> rows, std::initializer_list<int> columns);
	Grid* nested(Grid* grid, int row, int col, std::initializer_list<int> rows,
		std::initializer_list<int> cols, int span = 1, int height = 1);
	Label* label(Grid* g, int row, int col, const wstring& caption, int span = 1, bool bold = false);
	TextBox* edit(Grid* g, int row, int col, int span = 1, DWORD style = 0, bool watch = true);
	ComboBox* combo(Grid* g, int row, int col, bool editable, int span = 1);
	CheckBox* check(Grid* g, int row, int col, const wstring& caption, int span = 1);
	Button* button(Grid* g, int row, int col, const wstring& caption, Action action, int span = 1);
	ListBox* list(Section id, int row, int height);
	void select(ListBox* list, const vector<string>& names);
};

inline constexpr DWORD multiline = ES_MULTILINE | ES_WANTRETURN | ES_AUTOVSCROLL | WS_VSCROLL | WS_HSCROLL;
inline void useMonospace(TextBox* input) {
	auto font = input->getFont()->getLogFont();
	lstrcpyW(font.lfFaceName, L"Consolas");
	input->setFont(new dwt::Font(font));
}
inline string value(TextBox* input) { return fileLines(input->getText()); }
inline string value(ComboBox* input) { return utf8(input->getText()); }

} // namespace manager
