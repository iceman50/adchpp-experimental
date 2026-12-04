#ifndef ADCHPP_ADCHPP_TIME_H_
#define ADCHPP_ADCHPP_TIME_H_

#include <chrono>
#include <optional>

namespace adchpp {
	namespace time {
		using SteadyClock = std::chrono::steady_clock;
		using OptionalTimestamp = std::optional<SteadyClock::time_point>;
	}
}

#endif /* TIME_H_ */
