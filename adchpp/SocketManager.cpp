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

#include "adchpp.h"

#include "SocketManager.h"

#include "LogManager.h"
#include "ManagedSocket.h"
#include "ServerInfo.h"
#include "SimpleXML.h"
#include "Core.h"

#ifdef HAVE_OPENSSL
#include <asio/ssl.hpp>
#include <openssl/err.h>
#endif

#include <asio/post.hpp>
#include <charconv>
#include <limits>
#include <string_view>
#include <type_traits>
#include <asio/ip/tcp.hpp>
#include <asio/ip/v6_only.hpp>

#include <set>

namespace adchpp {

using namespace std;
using namespace std::placeholders;
using namespace asio;


// Keep plugin callbacks in the queue, so shutdown releases them while their
// code and (for scripts) their Lua state are still loaded. Asio handlers carry
// only IDs and may be destroyed later by io_context.
struct SocketManager::JobQueue : enable_shared_from_this<JobQueue> {
	using Timer = asio::steady_timer;
	using Duration = Timer::duration;

	struct Job {
		Callback callback;
		unique_ptr<Timer> timer;
		Duration interval;
		const void* owner;
	};

	explicit JobQueue(io_context& io) : io(io) { }

	void post(const Callback& callback, const void* owner = nullptr) {
		FastMutex::Lock lock(mutex);
		if(stopped) return;
		const auto id = ++nextId;
		pending.emplace(id, Job{callback, nullptr, Duration::zero(), owner});
		try {
			asio::post(io, [this, id] { run(id); });
		} catch(...) {
			pending.erase(id);
			throw;
		}
	}

	void run(uint64_t id) {
		Callback callback;
		{
			FastMutex::Lock lock(mutex);
			auto found = pending.find(id);
			if(found == pending.end()) return;
			callback = std::move(found->second.callback);
			pending.erase(found);
		}
		callback();
	}

	template<typename InputDuration>
	Callback schedule(InputDuration input, bool repeat, const Callback& callback, const void* owner) {
		if constexpr (ratio_greater_v<typename InputDuration::period, Duration::period>) {
			if(input > std::chrono::duration_cast<InputDuration>(Duration::max()) ||
				input < std::chrono::duration_cast<InputDuration>(Duration::min()))
				throw out_of_range("Timer duration is too large");
		}
		const auto delay = std::chrono::duration_cast<Duration>(input);
		FastMutex::Lock lock(mutex);
		if(stopped) return [] {};
		const auto id = ++nextId;
		auto timer = make_unique<Timer>(io, delay);
		auto found = pending.emplace(id, Job{callback, std::move(timer), repeat ? delay : Duration::zero(), owner}).first;
		try {
			wait(id, *found->second.timer);
		} catch(...) {
			pending.erase(found);
			throw;
		}
		return [queue = weak_from_this(), id] {
			if(auto jobs = queue.lock()) jobs->cancel(id);
		};
	}

	void wait(uint64_t id, Timer& timer) {
		timer.async_wait([this, id](const error_code& ec) {
			if(ec) return;
			Callback callback;
			const void* owner;
			{
				FastMutex::Lock lock(mutex);
				auto found = pending.find(id);
				if(found == pending.end()) return;
				auto& job = found->second;
				owner = job.owner;
				if(job.interval == Duration::zero()) {
					callback = std::move(job.callback);
					pending.erase(found);
				} else {
					callback = job.callback;
					const auto expiry = job.timer->expiry();
					if(job.interval > Duration::zero() && expiry > Timer::time_point::max() - job.interval)
						job.timer->expires_at(Timer::time_point::max());
					else if(job.interval < Duration::zero() && expiry < Timer::time_point::min() - job.interval)
						job.timer->expires_at(Timer::time_point::min());
					else
						job.timer->expires_at(expiry + job.interval);
					wait(id, *job.timer);
				}
			}
			post(callback, owner);
		});
	}

	void cancel(uint64_t id) {
		// Destroy callbacks outside the lock; their destructors can run plugin code.
		decltype(pending)::node_type removed;
		{
			FastMutex::Lock lock(mutex);
			removed = pending.extract(id);
		}
	}

	void cancelOwner(const void* owner) {
		if(!owner) return;
		vector<decltype(pending)::node_type> removed;
		FastMutex::Lock lock(mutex);
		for(auto it = pending.begin(); it != pending.end();) {
			if(it->second.owner == owner) removed.push_back(pending.extract(it++));
			else ++it;
		}
	}

	void stop() {
		decltype(pending) removed;
		{
			FastMutex::Lock lock(mutex);
			stopped = true;
			pending.swap(removed);
		}
	}

	void start() {
		FastMutex::Lock lock(mutex);
		stopped = false;
	}

	io_context& io;
	FastMutex mutex;
	uint64_t nextId = 0;
	bool stopped = false;
	unordered_map<uint64_t, Job> pending;
};

SocketManager::SocketManager(Core &core) :
core(core),
jobs(make_shared<JobQueue>(io)),
prepared(false),
bufferSize(1024),
maxBufferSize(16 * 1024),
overflowTimeout(60 * 1000),
disconnectTimeout(10 * 1000),
tlsSummaryScheduled(false)
{
}

const string SocketManager::className = "SocketManager";

template<typename T>
class SocketStream : public AsyncStream {
public:
	template<typename X>
	SocketStream(X& x) : sock(x) { }

	template<typename X, typename Y>
	SocketStream(X& x, Y& y) : sock(x, y) { }

	~SocketStream() { dcdebug("SocketStream deleted\n"); }

	virtual size_t available() {
		return sock.lowest_layer().available();
	}

	virtual void setOptions(size_t bufferSize) {
#ifdef __linux__
		// A small fixed SO_RCVBUF disables Linux receive autotuning and can
		// stall a healthy sender. BufferSize specifies a minimum, not a cap.
		socket_base::receive_buffer_size current;
		sock.lowest_layer().get_option(current);
		if(static_cast<size_t>(current.value()) < bufferSize)
			sock.lowest_layer().set_option(socket_base::receive_buffer_size(bufferSize));
#else
		sock.lowest_layer().set_option(socket_base::receive_buffer_size(bufferSize));
#endif
		sock.lowest_layer().set_option(socket_base::send_buffer_size(bufferSize));
		// ADC exchanges short, latency-sensitive messages, including during login.
		sock.lowest_layer().set_option(ip::tcp::no_delay(true));
	}

	virtual std::string getIp() {
		try { return sock.lowest_layer().remote_endpoint().address().to_string(); }
		catch(const system_error&) { return Util::emptyString; }
	}

	virtual void prepareRead(const BufferPtr& buf, const Handler& handler) {
		if(buf) {
			sock.async_read_some(buffer(buf->data(), buf->size()), handler);
		} else {
			if constexpr (std::is_same_v<T, ip::tcp::socket>) {
				sock.async_wait(socket_base::wait_read, [handler](const error_code& ec) { handler(ec, 0); });
			} else {
				// The TLS engine may already hold decrypted bytes even when the
				// underlying socket is idle. Start the buffered TLS read directly.
				asio::post(sock.get_executor(), [handler] { handler({}, 0); });
			}
		}
	}

	virtual size_t read(const BufferPtr& buf) {
		return sock.read_some(buffer(buf->data(), buf->size()));
	}

	virtual void write(const BufferList& bufs, const Handler& handler) {
		if(bufs.size() == 1) {
			sock.async_write_some(buffer(bufs[0]->data(), bufs[0]->size()), handler);
		} else {
			auto n = std::min(bufs.size(), static_cast<size_t>(64));
			std::vector<const_buffer> buffers;
			buffers.reserve(n);

			const size_t maxBytes = 1024;

			for(size_t i = 0, total = 0; i < n && total < maxBytes; ++i) {
				auto left = maxBytes - total;
				auto bytes = min(bufs[i]->size(), left);
				buffers.push_back(const_buffer(bufs[i]->data(), bytes));
				total += bytes;
			}

			sock.async_write_some(buffers, handler);
		}
	}

	T sock;
};

class SimpleSocketStream : public SocketStream<ip::tcp::socket> {
	typedef SocketStream<ip::tcp::socket> Stream;

	struct ShutdownHandler {
		ShutdownHandler(const Handler& h) : h(h) { }
		void operator()() { error_code ec; h(ec, 0); }
		Handler h;
	};

public:
	SimpleSocketStream(asio::io_context& x) : Stream(x) { }

	virtual void init(const InitHandler& postInit) {
		postInit(error_code());
	}

	virtual void shutdown(const Handler& handler) {
		error_code ec;
		sock.shutdown(ip::tcp::socket::shutdown_send, ec);
		asio::post(sock.get_executor(), ShutdownHandler(handler));
	}

	virtual void close() {
		// Abortive close, just go away...
		if(sock.is_open()) {
			error_code ec;
			sock.close(ec); // Ignore errors
		}
	}
};

#ifdef HAVE_OPENSSL

class TLSSocketStream : public SocketStream<ssl::stream<ip::tcp::socket> > {
	typedef SocketStream<ssl::stream<ip::tcp::socket> > Stream;

	struct ShutdownHandler {
		ShutdownHandler(const Handler& h) : h(h) { }
		void operator()(const error_code &ec) { h(ec, 0); }
		Handler h;
	};

public:
	TLSSocketStream(io_context& x, ssl::context& y, SocketManager& manager_) : Stream(x, y), manager(manager_) { }

	virtual void init(const InitHandler& postInit) {
		sock.async_handshake(ssl::stream_base::server, std::bind(&TLSSocketStream::handleHandshake,
			this, std::placeholders::_1, postInit));
	}

	virtual void shutdown(const Handler& handler) {
		sock.async_shutdown(ShutdownHandler(handler));
	}

	virtual void close() {
		// Abortive close, just go away...
		if(sock.lowest_layer().is_open()) {
			error_code ec;
			sock.lowest_layer().close(ec); // Ignore errors
		}
	}

private:
	void handleHandshake(const error_code& ec, const InitHandler& postInit) {
		if(!ec) {
			SSL* ssl = sock.native_handle();
			const char* version = SSL_get_version(ssl);
#if OPENSSL_VERSION_NUMBER >= 0x30200000L
			const char* group = SSL_get0_group_name(ssl);
#else
			const char* group = 0;
#endif
			// A TLS 1.2 key exchange without a group is a static RSA one, which the default cipher list doesn't have.
			manager.recordTlsHandshake(version ? version : "unknown", group ? group : "no group");
		}
		postInit(ec);
	}

	SocketManager& manager;
};

#endif

static string formatEndpoint(const ip::tcp::endpoint& ep) {
	return (ep.address().is_v4() ? ep.address().to_string() + ':' : '[' + ep.address().to_string() + "]:")
		+ Util::toString(ep.port());
}

class SocketFactory : public enable_shared_from_this<SocketFactory>, NonCopyable {
public:
	SocketFactory(SocketManager& sm, const SocketManager::IncomingHandler& handler_, const ServerInfoPtr& info_, const ip::tcp::endpoint& endpoint) :
		sm(sm),
		acceptor(sm.io),
		handler(handler_),
		info(info_)
	{
		acceptor.open(endpoint.protocol());

#ifdef _WIN32
		// SO_REUSEADDR can allow another process to hijack a listening port on
		// Windows. Server sockets should claim their endpoint exclusively.
		const BOOL exclusive = TRUE;
		if(::setsockopt(acceptor.native_handle(), SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
			reinterpret_cast<const char*>(&exclusive), sizeof(exclusive)) == SOCKET_ERROR)
		{
			throw system_error(error_code(::WSAGetLastError(), std::system_category()));
		}
#else
		acceptor.set_option(socket_base::reuse_address(true));
#endif
		if(endpoint.protocol() == ip::tcp::v6()) {
			acceptor.set_option(ip::v6_only(true));
		}

		acceptor.bind(endpoint);
		acceptor.listen(socket_base::max_listen_connections);

#ifdef HAVE_OPENSSL
		if(info->secure()) {
		    context.reset(new ssl::context(ssl::context::tls_server));
		    SSL_CTX_set_security_level(context->native_handle(), info->TLSParams.securityLevel);
		    context->set_options(ssl::context::no_sslv2 | ssl::context::no_sslv3 | ssl::context::single_dh_use);
		    context->use_certificate_chain_file(info->TLSParams.cert);
		    context->use_private_key_file(info->TLSParams.pkey, ssl::context::pem);
		    if (!info->TLSParams.dh.empty()) {
			    context->use_tmp_dh_file(info->TLSParams.dh);
		    }
		    if (!SSL_CTX_set_min_proto_version(context->native_handle(), info->TLSParams.minVersion)) {
			    throw runtime_error("Unable to set the minimum TLS version");
		    }
		    if (!info->TLSParams.cipherSuites13.empty() &&
			    !SSL_CTX_set_ciphersuites(context->native_handle(), info->TLSParams.cipherSuites13.c_str())) {
			    throw runtime_error("No configured TLS 1.3 cipher suite is available");
		    }
		    // The cipher suites of TLS 1.2 and earlier: forward secret ones only, unless the hub's owner chose otherwise.
		    const string& ciphers = info->TLSParams.cipherSuites12.empty() ? string(DEFAULT_TLS12_CIPHERS) : info->TLSParams.cipherSuites12;
		    if (!SSL_CTX_set_cipher_list(context->native_handle(), ciphers.c_str())) {
			    ERR_clear_error();
			    throw runtime_error("None of the TLS 1.2 cipher suites in CipherSuites1_2 (" + ciphers + ") is available");
		    }

		    // Key exchange groups, the post-quantum hybrid first. "DEFAULT" leaves the library's own list.
		    const bool defaultGroups = info->TLSParams.groups.empty();
		    const string& groups = defaultGroups ? string(DEFAULT_TLS_GROUPS) : info->TLSParams.groups;
		    if (groups != "DEFAULT" && !SSL_CTX_set1_groups_list(context->native_handle(), groups.c_str())) {
			    ERR_clear_error();
			    if (!defaultGroups) {
				    throw runtime_error("The key exchange groups in Groups (" + groups + ") are not valid");
			    }
			    // The library is too old for the group list syntax: keep its groups rather than lose TLS.
			    LOGC(sm.getCore(), SocketManager::className, "This OpenSSL doesn't know the default key exchange groups; using its own, without the post-quantum hybrid unless it has one");
		    }
		}
#endif

		LOGC(sm.getCore(), SocketManager::className,
			"Listening on " + formatEndpoint(endpoint) +
			" (IPv" + string(endpoint.address().is_v6() ? "6" : "4") +
			", Encrypted: " + (info->secure() ? "Yes)" : "No)"));
	}

	void prepareAccept() {
		if(!sm.work) {
			return;
		}

#ifdef HAVE_OPENSSL
		if(context) {
			auto s = make_shared<TLSSocketStream>(sm.io, *context, sm);
			auto socket = make_shared<ManagedSocket>(sm, s);
			acceptor.async_accept(s->sock.lowest_layer(), std::bind(&SocketFactory::handleAccept, shared_from_this(), std::placeholders::_1, socket));
		} else {
#endif
			auto s = make_shared<SimpleSocketStream>(sm.io);
			auto socket = make_shared<ManagedSocket>(sm, s);
			acceptor.async_accept(s->sock.lowest_layer(), std::bind(&SocketFactory::handleAccept, shared_from_this(), std::placeholders::_1, socket));
#ifdef HAVE_OPENSSL
		}
#endif
	}

	void handleAccept(const error_code& ec, const ManagedSocketPtr& socket) {
		if(!acceptor.is_open()) {
			return;
		}
		if(!ec) {
			try {
				socket->sock->setOptions(sm.getBufferSize());
				socket->setIp(socket->sock->getIp());
			} catch(const system_error& e) {
				LOGC(sm.getCore(), SocketManager::className, "Unable to configure connection: " + string(e.what()));
				socket->sock->close();
				prepareAccept();
				return;
			}
		}

		completeAccept(ec, socket);

		prepareAccept();
	}

	void completeAccept(const error_code& ec, const ManagedSocketPtr& socket) {
		handler(socket);
		socket->completeAccept(ec);
	}

	void close() {
		error_code ec;
		acceptor.close(ec);
	}

	SocketManager &sm;
	ip::tcp::acceptor acceptor;
	SocketManager::IncomingHandler handler;
	ServerInfoPtr info;

#ifdef HAVE_OPENSSL
	unique_ptr<ssl::context> context;
#endif

};

void SocketManager::prepare() {
	if(prepared) {
		return;
	}

	LOG(SocketManager::className, "Starting");

	prepared = true;
	work.emplace(io.get_executor());
	jobs->start();
	activeListeners.clear();
	listenersReady = true;
	set<string> endpoints;

	for(auto i = servers.begin(), iend = servers.end(); i != iend; ++i) {
		auto& si = *i;
		using ip::tcp;
		typedef pair<string, int> BindRequest;
		vector<BindRequest> requests;
		if(!si->bind4.empty() || !si->bind6.empty()) {
			if(!si->bind4.empty()) {
				requests.push_back(make_pair(si->bind4, 4));
			}
			if(!si->bind6.empty()) {
				requests.push_back(make_pair(si->bind6, 6));
			}
		} else {
			requests.push_back(make_pair(si->ip, 0));
		}

		for(vector<BindRequest>::const_iterator request = requests.begin(); request != requests.end(); ++request) {
			tcp::resolver::results_type local;
			try {
				tcp::resolver r(io);
				const tcp::resolver::flags flags = tcp::resolver::address_configured |
					tcp::resolver::passive;
				if(request->second == 4) {
					local = r.resolve(tcp::v4(), request->first, si->port, flags);
				} else if(request->second == 6) {
					local = r.resolve(tcp::v6(), request->first, si->port, flags);
				} else {
					local = r.resolve(request->first, si->port, flags);
				}
			} catch(const std::exception& e) {
				const string bindAddress = request->first.empty() ? "<all interfaces>" : request->first;
				LOG(SocketManager::className, "Unable to resolve listener " + bindAddress + ':' +
					si->port + ": " + e.what());
				listenersReady = false;
				continue;
			}

			// An unspecified address may resolve to both families. Each explicit
			// bind request, including each side of a dual-stack pair, needs a socket.
			const auto previous = activeListeners.size();
			for(const auto& entry : local) {
				const auto endpoint = entry.endpoint();
				const string formatted = formatEndpoint(endpoint);
				if(endpoints.find(formatted) != endpoints.end()) {
					LOG(SocketManager::className, "Skipping duplicate listener " + formatted);
					continue;
				}

				try {
					auto factory = make_shared<SocketFactory>(*this, incomingHandler, si, endpoint);
					factory->prepareAccept();
					factories.push_back(factory);
					endpoints.insert(formatted);
					const bool v6 = endpoint.address().is_v6();
					activeListeners.push_back(ActiveListener(Util::toString(endpoint.port()),
						v6, si->secure(), v6 ? si->address6 : si->address4));
				} catch(const std::exception& e) {
					LOG(SocketManager::className, "Unable to bind listener " + formatted + ": " + e.what());
				}
			}
			if(activeListeners.size() == previous) listenersReady = false;
		}
	}
}

bool SocketManager::getActiveListener(const string& port, bool v6, string& publicAddress,
	unsigned int* securityModes) const
{
	publicAddress.clear();
	if(securityModes) {
		*securityModes = 0;
	}
	bool found = false;
	for(vector<ActiveListener>::const_iterator i = activeListeners.begin(); i != activeListeners.end(); ++i) {
		if(i->port != port || i->v6 != v6) {
			continue;
		}
		found = true;
		if(securityModes) {
			*securityModes |= i->secure ? 2U : 1U;
		}
		if(!i->publicAddress.empty()) {
			if(!publicAddress.empty() && publicAddress != i->publicAddress) {
				publicAddress.clear();
				return false;
			}
			publicAddress = i->publicAddress;
		}
	}
	return found;
}

int SocketManager::run() {
	prepare();

	io.run();

	io.restart();
	jobs->start();

	return 0;
}

void SocketManager::closeFactories() {
	for(auto i = factories.begin(), iend = factories.end(); i != iend; ++i) {
		(*i)->close();
	}
	factories.clear();
	activeListeners.clear();
	prepared = false;
}

// The script API accepts hours, minutes, seconds and fractional seconds.
// Legacy scripts can use any of these delimiters and up to microsecond precision.
static std::chrono::microseconds parseDuration(string_view value) {
	if(value.empty()) throw invalid_argument("Empty timer duration");
	const bool negative = value.front() == '-';
	constexpr string_view separators = "-:,.";
	int64_t fields[4] = {};
	for(size_t i = 0; i < 4; ++i) {
		auto first = value.find_first_not_of(separators);
		if(first == string_view::npos) break;
		value.remove_prefix(first);
		auto end = value.find_first_of(separators);
		auto field = value.substr(0, end);
		if(i == 3) field = field.substr(0, 6);
		const size_t digits = field.size();
		if(field.front() == '+') field.remove_prefix(1);
		auto parsed = from_chars(field.data(), field.data() + field.size(), fields[i]);
		if(parsed.ec != errc{} || parsed.ptr != field.data() + field.size())
			throw invalid_argument("Invalid timer duration");
		if(i == 3) {
			for(size_t n = digits; n < 6; ++n) fields[i] *= 10;
		}
		if(end == string_view::npos) break;
		value.remove_prefix(end);
	}
	if(fields[0] > numeric_limits<int>::max() || fields[1] > 65535 || fields[2] > 65535)
		throw out_of_range("Timer duration is too large");
	auto duration = std::chrono::hours(fields[0]) + std::chrono::minutes(fields[1]) +
		std::chrono::seconds(fields[2]) + std::chrono::microseconds(fields[3]);
	return negative ? -duration : duration;
}

void SocketManager::addJob(const Callback& callback) throw() {
	jobs->post(callback);
}

void SocketManager::addJob(const long msec, const Callback& callback, const void* owner) {
	jobs->schedule(std::chrono::milliseconds(msec), false, callback, owner);
}

void SocketManager::addJob(const string& duration, const Callback& callback, const void* owner) {
	jobs->schedule(parseDuration(duration), false, callback, owner);
}

SocketManager::Callback SocketManager::addTimedJob(const long msec, const Callback& callback, const void* owner) {
	return jobs->schedule(std::chrono::milliseconds(msec), true, callback, owner);
}

SocketManager::Callback SocketManager::addTimedJob(const string& duration, const Callback& callback, const void* owner) {
	return jobs->schedule(parseDuration(duration), true, callback, owner);
}

void SocketManager::cancelJobs(const void* owner) {
	jobs->cancelOwner(owner);
}

void SocketManager::recordTlsHandshake(const std::string& version, const std::string& group) {
	bool schedule = false;
	{
		FastMutex::Lock l(tlsMutex);
		++tlsHandshakes[version + " " + group];
		if(!tlsSummaryScheduled) {
			tlsSummaryScheduled = true;
			schedule = true;
		}
	}
	if(schedule) {
		addTimedJob(60L * 60 * 1000, std::bind(&SocketManager::logTlsSummary, this));
	}
}

void SocketManager::logTlsSummary() {
	std::map<std::string, size_t> counts;
	{
		FastMutex::Lock l(tlsMutex);
		counts.swap(tlsHandshakes);
	}
	if(counts.empty()) {
		return;
	}
	size_t total = 0, postQuantum = 0;
	string details;
	for(auto i = counts.begin(); i != counts.end(); ++i) {
		const bool pq = i->first.find("MLKEM") != string::npos;
		total += i->second;
		if(pq) {
			postQuantum += i->second;
		}
		details += (details.empty() ? "" : ", ") + Util::toString(static_cast<int>(i->second)) + " " + i->first + (pq ? " (post-quantum)" : "");
	}
	LOG(SocketManager::className, "TLS handshakes since the last summary: " + details + "; " +
		Util::toString(static_cast<int>(postQuantum)) + " of " + Util::toString(static_cast<int>(total)) + " used the post-quantum key exchange");
}

void SocketManager::shutdown() {
	logTlsSummary();
	{
		FastMutex::Lock lock(tlsMutex);
		tlsSummaryScheduled = false;
	}
	closeFactories();

	work.reset();
	jobs->stop();
	io.stop();
}

void SocketManager::onLoad(const SimpleXML& xml) throw() {
	servers.clear();
}

}
