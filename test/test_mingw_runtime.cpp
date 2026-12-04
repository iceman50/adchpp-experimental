// Exercise the real DLL boundary with the same link inputs as an external plugin.
#include <adchpp/adchpp.h>
#include <adchpp/File.h>

#include <cxxabi.h>
#include <exception>
#include <iostream>

int main() {
	auto core = GetModuleHandleA("adchpp.dll");
	if (!core) return 1;
	using GetGlobals = decltype(&__cxxabiv1::__cxa_get_globals);
	auto getGlobals = reinterpret_cast<GetGlobals>(GetProcAddress(core, "__cxa_get_globals"));
	if (!getGlobals || getGlobals() != __cxxabiv1::__cxa_get_globals()) {
		std::cerr << "The host and core have separate exception runtimes\n";
		return 1;
	}

	const std::string name(128, 'x');
	if (adchpp::File::getFileName("C:\\folder\\" + name) != name) return 1;

	std::exception_ptr saved;
	try {
		adchpp::File missing("", adchpp::File::READ);
	} catch (const adchpp::FileException&) {
		saved = std::current_exception();
	}
	if (!saved) return 1;
	try {
		std::rethrow_exception(saved);
	} catch (const adchpp::FileException& error) {
		if (error.getError().empty()) return 1;
	}
	std::cout << "Shared exception state, cross-DLL FileException and string ownership passed\n";
}
