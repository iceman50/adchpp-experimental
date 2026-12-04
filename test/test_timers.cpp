// From PowerShell at the repository root, after the experimental debug MinGW x64 build:
//   $hubBin = (Resolve-Path build/experimental/debug-mingw-x64/bin).Path
//   $asio = "build/asio-asio-1-30-2/asio/include" # standalone Asio include directory used for the build
//   g++ -std=c++17 -DASIO_STANDALONE -I. "-I$asio" test/test_timers.cpp "-L$hubBin" -ladchpp -lws2_32 -o build/experimental/test_timers.exe
//   $env:Path = "$hubBin;$env:Path"
//   ./build/experimental/test_timers.exe
#include <adchpp/adchpp.h>
#include <adchpp/Core.h>
#include <adchpp/SocketManager.h>
#include <future>
#include <iostream>
#include <stdexcept>
#include <thread>

int main() {
	using adchpp::Core;
	auto core = Core::create("");
	int owner;
	auto& scheduler = core->getSocketManager();
	auto owned = std::make_shared<int>(1);
	std::weak_ptr<int> ownedWeak = owned;
	scheduler.addJob("1", [owned] {}, &owner);
	auto stopOwned = scheduler.addTimedJob(1000, [owned] {}, &owner);
	owned.reset();
	scheduler.cancelJobs(&owner);
	stopOwned();
	if(!ownedWeak.expired()) return 1;
	for(const std::string invalid : {"", "bad", "0:minute", "0:0:0.f"}) {
		try {
			core->addJob(invalid, [] {});
			std::cerr << "Invalid timer accepted: " << invalid << '\n';
			return 1;
		} catch(const std::invalid_argument&) {
		}
	}

	int fired = 0, repeated = 0, zero = 0, cancelled = 0;
	std::vector<int> order;
	core->addJob("-0:0:3", [&] { order.push_back(1); });
	core->addJob("0-0-0,0250009", [&] { order.push_back(2); ++fired; });
	auto stopZero = core->addTimedJob(0, [&] { ++zero; });
	auto never = core->addTimedJob("00:00:00.010", [&] { ++cancelled; });
	never();
	never();
	Core::Callback stopRepeat;
	stopRepeat = core->addTimedJob("00:00:00.010", [&] {
		if(++repeated == 2) {
			stopRepeat();
			stopRepeat();
		}
	});

	// A cancellation handle held beyond shutdown must not keep plugin callbacks alive.
	auto marker = std::make_shared<int>(1);
	std::weak_ptr<int> weak = marker;
	auto late = core->addTimedJob("1", [marker] {});
	marker.reset();
	std::promise<void> running;
	auto started = running.get_future();
	core->addJob([&] { running.set_value(); });
	int fromWorker = 0;
	std::thread worker([&] {
		started.wait();
		for(int i = 0; i < 100; ++i)
			core->addJob([&] { ++fromWorker; });
		core->addJob(300, [&] { core->shutdown(); });
	});
	core->run();
	worker.join();
	stopZero();
	const bool releasedOnShutdown = weak.expired();
	bool restarted = false;
	core->addJob([&] {
		restarted = true;
		core->shutdown();
	});
	core->run();
	core.reset();
	late();
	if(fired != 1 || repeated != 2 || zero != 1 || cancelled != 0 || fromWorker != 100 ||
		order != std::vector<int>{1, 2} || !releasedOnShutdown || !restarted) {
		std::cerr << "Timer scheduling or cancellation failed\n";
		return 1;
	}
	return 0;
}
