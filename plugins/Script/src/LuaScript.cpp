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
#include "LuaScript.h"

#include "LuaEngine.h"

#include <adchpp/Core.h>
#include <adchpp/File.h>
#include <adchpp/LogManager.h>
#include <adchpp/Util.h>

#ifdef _WIN32
#include <direct.h>
#else
#ifndef MAX_PATH
#define MAX_PATH PATH_MAX
#endif

#endif

extern "C" {
#include <lua.h>
#include <lualib.h>
#include <lauxlib.h>
}

using namespace std;

const string LuaScript::className = "LuaScript";

LuaScript::LuaScript(Engine* engine) : Script(engine) {
}

LuaScript::~LuaScript() {
	if(!filename.empty()) getEngine()->call("unloaded", filename);
}

bool LuaScript::loadFile(const string& path, const string& filename_) {
	auto engine = getEngine();
	char old_dir[MAX_PATH];
	const auto absPath = File::makeAbsolutePath(path);
	if(!getcwd(old_dir, MAX_PATH) || chdir(absPath.c_str()) != 0) {
		LOGC(engine->core, className, "Cannot enter script directory " + absPath);
		return false;
	}

	auto state = engine->l;
	const int error = luaL_loadfile(state, filename_.c_str()) || lua_pcall(state, 0, 0, 0);
	if(!error) {
		filename = filename_;
		engine->call("loaded", filename);
	}
	if(chdir(old_dir) != 0) {
		LOGC(engine->core, className, "Cannot restore working directory");
		return false;
	}
	if(error) {
		const char* detail = lua_tostring(state, -1);
		LOGC(engine->core, className, "Failed loading " + filename_ + ": " + (detail ? detail : "Lua error"));
		lua_pop(state, 1);
		return false;
	}
	return true;
}

void LuaScript::getStats(string& str) const {
	str += filename + "\n";
}

LuaEngine* LuaScript::getEngine() const {
	return static_cast<LuaEngine*>(engine);
}

