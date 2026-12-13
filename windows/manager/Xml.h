// Copyright (C) 2026 iceman50. GPL-3.0-or-later.
#pragma once

#include "Config.h"
#include <memory>

namespace manager {

// All paths used for DOM queries are application constants.
class Xml {
public:
	explicit Xml(const string& source);
	string serialize() const;
	string name() const;
	string text() const;
	void text(const string& value);
	string attr(const string& key, const string& fallback = {}) const;
	void setAttr(const string& key, const string& value);
	vector<Xml> select(const string& path) const;
	Xml append(const string& tag);
	void attach(Xml& child);
	Xml ensure(const string& tag);
	void remove();
	string setting(const string& tag, const string& fallback = {}) const;
	void setSetting(const string& tag, const string& value);

	// Attributes and simple elements can be edited without knowing the plugin schema.
	void fields(vector<std::pair<string, Xml>>& out, const string& path = {}) const;
private:
	struct Node;
	std::shared_ptr<Node> node;
	explicit Xml(std::shared_ptr<Node> node) : node(std::move(node)) {}
};

} // namespace manager
