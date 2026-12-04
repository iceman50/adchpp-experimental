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

#ifndef ADCHPP_VERSION_H
#define ADCHPP_VERSION_H

namespace adchpp {
	ADCHPP_DLL extern std::string appName;
	ADCHPP_DLL extern std::string versionString;
	ADCHPP_DLL extern float versionFloat;
}

// Increment when the public C++ plugin API changes.
#define ADCHPP_PLUGIN_API_VERSION 2

#ifdef ADCHPP_MINGW_CORE_RUNTIME
#include <bits/gthr.h>

// pluginLoad passes C++ objects across the DLL boundary. Tag builds that
// import the core's GCC runtime, including ABI choices that change STL types.
namespace adchpp {
inline constexpr int mingwPluginVersion =
	(ADCHPP_PLUGIN_API_VERSION << 24) | (__GNUC__ << 16) | (__GNUC_MINOR__ << 8)
	| _GLIBCXX_USE_CXX11_ABI
#ifdef _GLIBCXX_DEBUG
	| 2
#endif
#ifdef _DEBUG
	| 4
#endif
#ifdef _UCRT
	| 8
#endif
#ifdef GCC_GTHR_WIN32_H
	| 16
#endif
	;
}
#define PLUGINVERSION adchpp::mingwPluginVersion
#else
#define PLUGINVERSION ADCHPP_PLUGIN_API_VERSION
#endif

#endif // VERSION_H
