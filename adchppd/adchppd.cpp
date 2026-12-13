/*
 * Copyright (C) 2006-2025 Jacek Sieka, arnetheduck on gmail point com
 * Copyright (C) 2026 iceman50
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.
 */

#include <adchpp/adchpp.h>
#include <adchpp/common.h>

#include "adchppd.h"

#include <adchpp/Util.h>
#include <adchpp/ClientManager.h>
#include <adchpp/LogManager.h>
#include <adchpp/SocketManager.h>
#include <adchpp/PluginManager.h>
#include <adchpp/Entity.h>
#include <adchpp/File.h>
#include <adchpp/SimpleXML.h>
#include <adchpp/Core.h>

#include <charconv>
#include <climits>

using namespace adchpp;
using namespace std;

namespace {
const uint16_t protoVersions[] = {TLS1_VERSION, TLS1_1_VERSION, TLS1_2_VERSION, TLS1_3_VERSION};

int number(const string& name, const string& value, int minimum = 0, int maximum = INT_MAX) {
	int parsed;
	auto result = from_chars(value.data(), value.data() + value.size(), parsed);
	if(result.ec != errc() || result.ptr != value.data() + value.size() || parsed < minimum || parsed > maximum)
		throw Exception(name + " must be an integer between " + to_string(minimum) + " and " + to_string(maximum));
	return parsed;
}
}

void prepareHub(Core& core) {
	SimpleXML xml;

	xml.fromXML(File(File::makeAbsolutePath(core.getConfigPath(), "adchpp.xml"), File::READ, File::OPEN).read());

	xml.resetCurrentChild();
	if(xml.getChildName() != "ADCHubPlusPlus") throw Exception("Expected ADCHubPlusPlus in adchpp.xml");

	xml.stepIn();

	while(xml.findChild(Util::emptyString)) {
		if(xml.getChildName() == "Settings") {
			xml.stepIn();

			while(xml.findChild(Util::emptyString)) {

				printf("Processing %s\n", xml.getChildName().c_str());
				if(xml.getChildName() == "HubName") {
					core.getClientManager().getEntity(AdcCommand::HUB_SID)->setField("NI", xml.getChildData());
				} else if(xml.getChildName() == "Description") {
					core.getClientManager().getEntity(AdcCommand::HUB_SID)->setField("DE", xml.getChildData());
				} else if(xml.getChildName() == "Log") {
					core.getLogManager().setEnabled(xml.getChildData() == "1");
				} else if(xml.getChildName() == "LogFile") {
					core.getLogManager().setLogFile(xml.getChildData());
				} else if(xml.getChildName() == "MaxCommandSize") {
					core.getClientManager().setMaxCommandSize(number(xml.getChildName(), xml.getChildData()));
				} else if(xml.getChildName() == "BufferSize") {
					core.getSocketManager().setBufferSize(number(xml.getChildName(), xml.getChildData(), 256));
				} else if(xml.getChildName() == "MaxBufferSize") {
					core.getSocketManager().setMaxBufferSize(number(xml.getChildName(), xml.getChildData()));
				} else if(xml.getChildName() == "OverflowTimeout") {
					core.getSocketManager().setOverflowTimeout(number(xml.getChildName(), xml.getChildData()));
				} else if(xml.getChildName() == "OverflowLimit") {
					core.getClientManager().setOverflowLimit(number(xml.getChildName(), xml.getChildData(), 0, 100));
				} else if(xml.getChildName() == "DisconnectTimeout") {
					core.getSocketManager().setDisconnectTimeout(number(xml.getChildName(), xml.getChildData()));
				} else if(xml.getChildName() == "LogTimeout") {
					core.getClientManager().setLogTimeout(number(xml.getChildName(), xml.getChildData()));
				}
			}

			xml.stepOut();
		} else if(xml.getChildName() == "Servers") {
			xml.stepIn();

			ServerInfoList servers;

			while(xml.findChild("Server")) {
				auto server = make_shared<ServerInfo>();
				server->port = to_string(number("Port", xml.getChildAttrib("Port"), 1, 65535));
				server->ip = xml.getChildAttrib("BindAddress", Util::emptyString);
				server->bind4 = xml.getChildAttrib("BindAddress4", Util::emptyString);
				server->bind6 = xml.getChildAttrib("BindAddress6", Util::emptyString);
				server->address4 = xml.getChildAttrib("HubAddress4", Util::emptyString);
				server->address6 = xml.getChildAttrib("HubAddress6", Util::emptyString);

				const string tls = xml.getChildAttrib("TLS", "0");
				if(tls != "0" && tls != "1") throw Exception("TLS must be 0 or 1");
				if(tls == "1") {
#ifndef HAVE_OPENSSL
					throw Exception("TLS requested but this daemon was built without OpenSSL");
#else
					const auto cert = xml.getChildAttrib("Certificate");
					const auto key = xml.getChildAttrib("PrivateKey");
					if(cert.empty() || key.empty()) throw Exception("TLS requires Certificate and PrivateKey");
					auto& params = server->TLSParams;
					params.cert = File::makeAbsolutePath(cert);
					params.pkey = File::makeAbsolutePath(key);
					// TrustedPath is a legacy setting. Server-only TLS does not authenticate client certificates.
					if(!xml.getChildAttrib("TrustedPath").empty())
						LOGC(core, "adchppd", "TrustedPath is unused for server-only TLS");
					const auto dh = xml.getChildAttrib("DHParams");
					if(!dh.empty()) params.dh = File::makeAbsolutePath(dh);
					params.cipherSuites13 = xml.getChildAttrib("CipherSuites1_3");
					params.cipherSuites12 = xml.getChildAttrib("CipherSuites1_2");
					params.groups = xml.getChildAttrib("Groups");
					params.minVersion = protoVersions[number("MinVersion", xml.getChildAttrib("MinVersion", "2"), 0, 3)];
					params.securityLevel = number("SecurityLevel", xml.getChildAttrib("SecurityLevel", "1"), 0, 5);
#endif
				}
				servers.push_back(server);
			}

			core.getSocketManager().setServers(servers);

			xml.stepOut();
		} else if(xml.getChildName() == "Plugins") {
			auto path = xml.getChildAttrib("Path");
#ifndef _WIN32
			// Lua temporarily changes directories while loading a script. Keep
			// the native plugins and Lua modules anchored to the same location.
			path = File::makeAbsolutePath(Util::getAppPath(), path);
			if(!path.empty() && path.back() != '/') path += '/';
#endif
			core.getPluginManager().setPluginPath(path);
			xml.stepIn();
			StringList plugins;
			while(xml.findChild("Plugin")) {
				plugins.push_back(xml.getChildData());
			}

			core.getPluginManager().setPluginList(plugins);
			xml.stepOut();
		}
	}

	xml.stepOut();

	// The daemon requires a listener. Embedded users of Core may run only timers.
	auto& sockets = core.getSocketManager();
	sockets.prepare();
	if(!sockets.hasActiveListeners())
		throw Exception("No listeners started. Check adchpp.xml and the hub log.");
	if(!sockets.allListenersReady())
		throw Exception("One or more configured listeners failed. Check adchpp.xml and the hub log.");
	core.prepare();
}
