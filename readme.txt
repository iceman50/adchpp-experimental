= ADCH++ Experimental - A hub for ADC

This branch migrates the hub to C++17 and standalone Asio. All binaries and
plugins built from it are experimental. Native plugins use API version 2
and must be rebuilt together with the hub. Use a separate test configuration.

Windows x64 releases use MinGW-w64. The hub, plugins and Lua bindings share
the GNU C++ and exception runtimes in `adchpp.dll`. Use the complete
experimental binary set when migrating an existing installation. Third-party
native plugins need the matching toolchain and import library.

Install the https://github.com/chriskohlhoff/asio/releases/tag/asio-1-30-2[standalone Asio 1.30.2 headers] in your compiler include path, or pass
`asio_include=/path/to/asio/include` to SCons. This directory contains
`asio.hpp`. Build products are written under `build/experimental/`.

== Introduction

ADCH++ is a hub for the ADC network. It implements the
https://adc.sourceforge.io/ADC.html[ADC protocol]. The core application is very
simple, but extensible using plugins. Among the standard plugins there is a
scripting plugin that allows hub owners to further customize the hub using 
several scripting languages.

== License

ADCH++ is licensed under the GPL. For details, see license.txt supplied with
the application. A side effect of the license is that any plugins you write
must be released under a license compatible with the GPL.

== Download

The upstream ADCH++ releases are available from
https://sourceforge.net/projects/adchpp[SourceForge]. Build the experimental
version from the `experimental/cxx17-no-boost` branch of this Git checkout.

== Documentation

ADCH++ documentation is divided to two parts:
. Basic guide: a setup guide for beginners who want to get started using ADCH++,
available at https://adchpp.sourceforge.io/user_guide/basic_guide.html
. Expert guide: for advanced/expert users who interested in scripting, compiling
or contributing to ADCH++, available at
https://adchpp.sourceforge.io/user_guide/expert_guide.html

The latest revision of these documentation is available under the "docs" 
folder in the ADCH++ release packages as well as in the ADCH++ repository at
https://sourceforge.net/p/adchpp/code

== Optional cross-platform configuration UI

The standalone PyQt6 configuration manager supports initial setup, core and
listener settings, registered users, and plugin configuration. It is installed
and run independently, so the normal ADCH++ build has no Python or Qt
dependency. See `adchpp-ui/README.md` for setup and usage details.

== Donations

If you feel like helping out but don't know how to, this is obviously a good way
=)

https://www.paypal.com/cgi-bin/webscr?cmd=_xclick&business=arnetheduck%40gmail%2ecom&item_name=DCPlusPlus&no_shipping=1&return=http%3a%2f%2fdcplusplus%2esf%2enet%2f&cancel_return=http%3a%2f%2fdcplusplus%2esf%2enet%2f&cn=Greeting&tax=0&currency_code=EUR&bn=PP%2dDonationsBF&charset=UTF%2d8[Donate!]

// vim: set syntax=asciidoc:
