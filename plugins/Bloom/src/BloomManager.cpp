/*
 * Copyright (C) 2006-2025 Jacek Sieka, arnetheduck on gmail point com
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

#include "stdinc.h"
#include "BloomManager.h"

#include <adchpp/LogManager.h>
#include <adchpp/Client.h>
#include <adchpp/AdcCommand.h>
#include <adchpp/Util.h>
#include <adchpp/PluginManager.h>
#include <adchpp/Core.h>
#include <charconv>

using namespace std;
using namespace std::placeholders;
using namespace adchpp;

const string BloomManager::className = "BloomManager";

static const uint32_t FEATURE = AdcCommand::toFourCC("BLO0");

// TODO Make configurable
const size_t h = 24;

struct PendingItem {
	PendingItem(size_t m_, size_t k_) : m(m_), k(k_) { buffer.reserve(m/8); }
	ByteVector buffer;
	size_t m;
	size_t k;
};

BloomManager::BloomManager(Core &core) : searches(0), tthSearches(0), stopped(0), core(core) {
	LOG(className, "Starting");
}

void BloomManager::init() {
	auto &cm = core.getClientManager();
	receiveConn = manage(cm.signalReceive().connect(std::bind(&BloomManager::onReceive, this, _1, _2, _3)));
	sendConn = manage(cm.signalSend().connect(std::bind(&BloomManager::onSend, this, _1, _2, _3)));

	auto &pm = core.getPluginManager();
	bloomHandle = pm.registerPluginData(&PluginData::simpleDataDeleter<HashBloom>);
	pendingHandle = pm.registerPluginData(&PluginData::simpleDataDeleter<PendingItem>);

	statsConn = manage(pm.onCommand("stats", std::bind(&BloomManager::onStats, this, _1)));

	cm.getEntity(AdcCommand::HUB_SID)->addSupports(FEATURE);
}

bool BloomManager::hasBloom(Entity& c) const {
	return c.getPluginData(bloomHandle);
}

bool BloomManager::hasTTH(Entity& c,const TTHValue& tth) const {
	HashBloom* bloom = reinterpret_cast<HashBloom*>(c.getPluginData(bloomHandle));
	return !bloom || bloom->match(tth);
}

int64_t BloomManager::getSearches() const {
	return searches;
}

int64_t BloomManager::getTTHSearches() const {
	return tthSearches;
}

int64_t BloomManager::getStoppedSearches() const {
	return stopped;
}

BloomManager::~BloomManager() {
	LOG(className, "Shutting down");
}

void BloomManager::onReceive(Entity& e, AdcCommand& cmd, bool& ok) {
	Client* cc = dynamic_cast<Client*>(&e);
	if(!cc) {
		return;
	}

	Client& c = *cc;
	if(cmd.getCommand() == AdcCommand::CMD_INF && c.hasSupport(FEATURE)) {
		string count;
		if(!cmd.getParam("SF", 0, count)) {
			string shareSize;
			if(!cmd.getParam("SS", 0, shareSize))
				return;
			count = e.getField("SF");
		}
		uint64_t files = 0;
		auto parsed = std::from_chars(count.data(), count.data() + count.size(), files);
		if(parsed.ec != std::errc() || parsed.ptr != count.data() + count.size() || files == 0) {
			e.clearPluginData(bloomHandle);
			return;
		}
		if(e.getPluginData(pendingHandle)) {
			// Finish the outstanding transfer before requesting another filter.
			return;
		}

		e.clearPluginData(bloomHandle);

		// h-bit indices can address at most 2^h bits, regardless of share size.
		const size_t maxBits = size_t{1} << h;
		const size_t n = static_cast<size_t>(min<uint64_t>(files, maxBits));
		size_t k = HashBloom::get_k(n, h);
		size_t m = static_cast<size_t>(min<uint64_t>(HashBloom::get_m(n, k), maxBits));

		e.setPluginData(pendingHandle, new PendingItem(m, k));

		AdcCommand get(AdcCommand::CMD_GET);
		get.addParam("blom");
		get.addParam("/");
		get.addParam("0");
		get.addParam(Util::toString(m/8));
		get.addParam("BK", Util::toString(k));
		get.addParam("BH", Util::toString(h));
		c.send(get);
	} else if(cmd.getCommand() == AdcCommand::CMD_SND) {
		if(cmd.getParameters().size() < 4) {
			return;
		}

		if(cmd.getParam(0) != "blom") {
			return;
		}

		PendingItem* pending = reinterpret_cast<PendingItem*>(e.getPluginData(pendingHandle));
		if(!pending) {
			c.send(AdcCommand(AdcCommand::SEV_FATAL, AdcCommand::ERROR_BAD_STATE, "Unexpected bloom filter update"));
			c.disconnect(Util::REASON_BAD_STATE);
			ok = false;
			return;
		}

		int64_t bytes = Util::toInt(cmd.getParam(3));

		if(bytes != static_cast<int64_t>(pending->m / 8)) {
			dcdebug("Disconnecting for invalid number of bytes: %d, %d\n", (int)bytes, (int)pending->m / 8);
			c.send(AdcCommand(AdcCommand::SEV_FATAL, AdcCommand::ERROR_PROTOCOL_GENERIC, "Invalid number of bytes"));
			c.disconnect(Util::REASON_PLUGIN);
			ok = false;
			e.clearPluginData(pendingHandle);
			return;
		}

		c.setDataMode(bind(&BloomManager::onData, this, _1, _2, _3), bytes);
		ok = false;
	}
}

void BloomManager::onSend(Entity& c, const AdcCommand& cmd, bool& ok) {
	if(!ok)
		return;

	if(cmd.getCommand() == AdcCommand::CMD_SCH) {
		searches++;
		string tmp;
		if(cmd.getParam("TR", 0, tmp)) {
			tthSearches++;
			if(!hasTTH(c,TTHValue(tmp)) || !adchpp::Util::toInt(c.getField("SF"))) {
				ok = false;
				stopped++;
			}
		}
	}
}

std::pair<size_t, size_t> BloomManager::getBytes() const {
	std::pair<size_t, size_t> bytes;
	auto &cm = core.getClientManager();
	for(auto i = cm.getEntities().begin(), iend = cm.getEntities().end(); i != iend; ++i) {
		auto bloom = reinterpret_cast<HashBloom*>(i->second->getPluginData(bloomHandle));
		if(bloom) {
			bytes.first++;
			bytes.second += bloom->size();
		}
	}

	return bytes;
}

void BloomManager::onData(Entity& c, const uint8_t* data, size_t len) {
	PendingItem* pending = reinterpret_cast<PendingItem*>(c.getPluginData(pendingHandle));
	if(!pending) {
		// Shouldn't happen
		return;
	}

	pending->buffer.insert(pending->buffer.end(), data, data + len);

	if(pending->buffer.size() == pending->m / 8) {
		HashBloom* bloom = new HashBloom();
		c.setPluginData(bloomHandle, bloom);
		bloom->reset(pending->buffer, pending->k, h);
		c.clearPluginData(pendingHandle);
		/* Mark the new filter as received */
		signalBloomReady_(c);
	}
}

void BloomManager::onStats(Entity& c) {
	string stats = "\nBloom filter statistics:";
	stats += "\nTotal outgoing searches: " + Util::toString(searches);
	stats += "\nOutgoing TTH searches: " + Util::toString(tthSearches) + " (" + Util::toString(tthSearches * 100. / searches) + "% of total)";
	stats += "\nStopped outgoing searches: " + Util::toString(stopped) + " (" + Util::toString(stopped * 100. / searches) + "% of total, " + Util::toString(stopped * 100. / tthSearches) + "% of TTH searches";
	auto bytes = getBytes();
	size_t clients = core.getClientManager().getEntities().size();
	stats += "\nClient support: " + Util::toString(bytes.first) + "/" + Util::toString(clients) + " (" + Util::toString(bytes.first * 100. / clients) + "%)";
	stats += "\nApproximate memory usage: " + Util::formatBytes(bytes.second) + ", " + Util::formatBytes(static_cast<double>(bytes.second) / clients) + "/client";
	c.send(AdcCommand(AdcCommand::CMD_MSG).addParam(stats));
}
