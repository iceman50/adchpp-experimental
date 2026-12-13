// Copyright (C) 2026 iceman50. GPL-3.0-or-later.
#include "Xml.h"
#include <windows.h>
// MinGW-w64 11 declares this unused SAX filter before its base class.
#ifdef __MINGW32__
#define __ISAXXMLFilter_INTERFACE_DEFINED__
#endif
#include <msxml6.h>
#include <wrl/client.h>

namespace manager {
using Microsoft::WRL::ComPtr;

namespace {
struct Bstr {
	BSTR value = nullptr;
	Bstr() = default;
	explicit Bstr(const string& s) : value(SysAllocString(wide(s).c_str())) {
		if(!value) throw std::bad_alloc();
	}
	~Bstr() { SysFreeString(value); }
	Bstr(const Bstr&) = delete;
	Bstr& operator=(const Bstr&) = delete;
	string str() const { return value ? utf8(value) : ""; }
};

void check(HRESULT hr) {
	require(SUCCEEDED(hr), "MSXML could not read or update the XML document.");
}
}

struct Xml::Node {
	ComPtr<IXMLDOMDocument2> doc;
	ComPtr<IXMLDOMNode> item;
};

Xml::Xml(const string& source) : node(std::make_shared<Node>()) {
	auto& doc = node->doc;
	check(CoCreateInstance(__uuidof(DOMDocument60), nullptr, CLSCTX_INPROC_SERVER,
		__uuidof(IXMLDOMDocument2), reinterpret_cast<void**>(doc.GetAddressOf())));
	check(doc->put_async(VARIANT_FALSE));
	check(doc->put_preserveWhiteSpace(VARIANT_TRUE));
	check(doc->put_validateOnParse(VARIANT_FALSE));
	check(doc->put_resolveExternals(VARIANT_FALSE));
	VARIANT prohibit{};
	prohibit.vt = VT_BOOL;
	prohibit.boolVal = VARIANT_TRUE;
	check(doc->setProperty(Bstr("ProhibitDTD").value, prohibit));
	VARIANT_BOOL ok = VARIANT_FALSE;
	require(source.find('\0') == string::npos, "XML contains a null character.");
	if(FAILED(doc->loadXML(Bstr(source).value, &ok)) || !ok) {
		ComPtr<IXMLDOMParseError> error;
		long line = 0;
		Bstr reason;
		if(SUCCEEDED(doc->get_parseError(&error)) && error) {
			error->get_line(&line);
			error->get_reason(&reason.value);
		}
		throw std::runtime_error("Invalid XML at line " + std::to_string(line) + ". " + reason.str());
	}
	ComPtr<IXMLDOMElement> root;
	check(doc->get_documentElement(&root));
	require(root.Get(), "The document needs a root element.");
	node->item = root;
}

string Xml::serialize() const {
	Bstr result;
	check(node->doc->get_xml(&result.value));
	return fileLines(result.value);
}

string Xml::name() const {
	Bstr value;
	check(node->item->get_nodeName(&value.value));
	return value.str();
}

string Xml::text() const {
	Bstr value;
	check(node->item->get_text(&value.value));
	return value.str();
}

void Xml::text(const string& value) {
	check(node->item->put_text(Bstr(value).value));
}

vector<Xml> Xml::select(const string& path) const {
	ComPtr<IXMLDOMNodeList> list;
	check(node->item->selectNodes(Bstr(path).value, &list));
	vector<Xml> result;
	ComPtr<IXMLDOMNode> item;
	while(list->nextNode(&item) == S_OK) {
		result.push_back(Xml(std::make_shared<Node>(Node{node->doc, item})));
	}
	return result;
}

string Xml::attr(const string& key, const string& fallback) const {
	auto values = select("@" + key);
	return values.empty() ? fallback : values.front().text();
}

void Xml::setAttr(const string& key, const string& value) {
	ComPtr<IXMLDOMElement> element;
	check(node->item.As(&element));
	Bstr name(key);
	if(value.empty()) {
		check(element->removeAttribute(name.value));
	} else {
		Bstr data(value);
		VARIANT argument{};
		argument.vt = VT_BSTR;
		argument.bstrVal = data.value;
		check(element->setAttribute(name.value, argument));
	}
}

Xml Xml::append(const string& tag) {
	ComPtr<IXMLDOMElement> element;
	check(node->doc->createElement(Bstr(tag).value, &element));
	check(node->item->appendChild(element.Get(), nullptr));
	return Xml(std::make_shared<Node>(Node{node->doc, element}));
}

void Xml::attach(Xml& child) {
	check(node->item->appendChild(child.node->item.Get(), nullptr));
}

Xml Xml::ensure(const string& tag) {
	auto list = select(tag);
	return list.empty() ? append(tag) : list.front();
}

void Xml::remove() {
	ComPtr<IXMLDOMNode> parent;
	check(node->item->get_parentNode(&parent));
	require(parent.Get(), "The node has no parent.");
	check(parent->removeChild(node->item.Get(), nullptr));
}

string Xml::setting(const string& tag, const string& fallback) const {
	auto list = select("Settings/" + tag);
	return list.empty() ? fallback : list.front().text();
}

void Xml::setSetting(const string& tag, const string& value) {
	auto item = ensure("Settings").ensure(tag);
	if(item.attr("type").empty())
		item.setAttr("type", tag == "HubName" || tag == "Description" || tag == "LogFile"
			? "string" : tag == "OverflowLimit" ? "unsignedByte" : "int");
	if(item.text() != value) item.text(value);
}

void Xml::fields(vector<std::pair<string, Xml>>& out, const string& path) const {
	auto prefix = path.empty() ? name() : path;
	for(auto& attr : select("@*")) out.emplace_back(prefix + " / @" + attr.name(), attr);
	auto children = select("*");
	if(children.empty() && (!text().empty() || select("@*").empty()))
		out.emplace_back(prefix, *this);
	std::map<string, int> counts;
	for(auto& child : children) ++counts[child.name()];
	std::map<string, int> indices;
	for(auto& child : children) {
		auto tag = child.name();
		auto label = prefix + " / " + tag;
		if(counts[tag] > 1) label += " " + std::to_string(++indices[tag]);
		child.fields(out, label);
	}
}

} // namespace manager
