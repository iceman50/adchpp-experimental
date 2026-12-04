-- Experimental member help, scheduled maintenance notices and operator reports.
local access = assert(_G.access, "Load access.lua before community.lua")
local adchpp = require("luadchpp")
local aio = require("aio")
local autil = require("autil")
local json = require("json")
local cm = adchpp.getCM()
local path = adchpp.Util_getCfgPath() .. "community.json"
local max_reports, page_size = 200, 10
local state

local function missing(file)
	local handle, _, code = io.open(file, "r")
	if handle then handle:close() end
	return code == 2 -- ENOENT
end

local function load_state(contents)
	local ok, data = aio.json_loader(contents)
	if not ok or type(data) ~= "table" or type(data.last_id) ~= "number" or
			type(data.reports) ~= "table" then
		return false, "Invalid community report queue"
	end
	for _, r in ipairs(data.reports) do
		if type(r) ~= "table" or type(r.id) ~= "number" or type(r.time) ~= "number"
				or type(r.notes) ~= "table" or type(r.reason) ~= "string"
				or type(r.reporter) ~= "string" or type(r.subject) ~= "string" then
			return false, "Invalid community report"
		end
	end
	local notice = data.maintenance
	if notice and (type(notice) ~= "table" or type(notice.due) ~= "number" or type(notice.text) ~= "string") then
		return false, "Invalid maintenance notice"
	end
	return true, data
end

if missing(path) and missing(path .. ".tmp") then
	state = { last_id = 0, reports = {} }
else
	local ok, data, err = aio.load_file(path, load_state)
	if ok then state = data end
	if err then adchpp.getLM():log("community", err) end
end

local function available(c)
	if state then return true end
	autil.reply(c, "Community data is unavailable. Please contact a hub operator.")
	return false
end

-- Mutate a candidate snapshot. Publish changes to readers only after the save succeeds.
local function copy(value)
	if type(value) ~= "table" then return value end
	local result = {}
	for k, v in pairs(value) do result[k] = copy(v) end
	return result
end

local function save(c, candidate)
	local err = aio.replace_file(path, json.encode(candidate))
	if err then
		adchpp.getLM():log("community", err)
		autil.reply(c, "Could not save the change. Please contact a hub operator.")
		return false
	end
	state = candidate
	return true
end

local function command(name, help, action, restricted, menu)
	access.commands[name] = {
		help = help, protected = restricted, user_command = menu,
		command = function(c, args)
			if c:getState() ~= adchpp.Entity_STATE_NORMAL then return end
			if restricted and not restricted(c) then
				autil.reply(c, "This command is for operators.")
				return
			end
			action(c, args:match("^%s*(.-)%s*$"))
		end
	}
end

command("start", "show the new member guide", function(c)
	local lines = { "Getting started" }
	if access.commands.about then table.insert(lines, "+about and +rules show this hub's purpose and sharing rules.") end
	table.insert(lines, "Use your client's search to find shared files. Select a result to start a download.")
	table.insert(lines, "+myconnection shows your connection and upload slots.")
	table.insert(lines, "+maint shows planned downtime. Use +report nick reason to contact the operators privately.")
	table.insert(lines, "+help lists the commands available to you.")
	autil.reply(c, table.concat(lines, "\n"))
end)

command("myconnection", "show your connection and client-advertised addresses and slots", function(c)
	local ip = c:getIp()
	local family = "unknown"
	if ip ~= "" then
		family = (ip:find(":", 1, true) and not ip:lower():match("^::ffff:%d+%.")) and "IPv6" or "IPv4"
	end
	local lines = { "Hub connection: " .. family .. " " .. ip }
	for _, field in ipairs({ {"I4", "Advertised IPv4"}, {"I6", "Advertised IPv6"},
			{"SL", "Total upload slots"}, {"FS", "Free upload slots"} }) do
		local value = c:getField(field[1])
		table.insert(lines, field[2] .. ": " .. (value ~= "" and value or "not reported"))
	end
	autil.reply(c, table.concat(lines, "\n"))
end)

local function valid_text(text, limit)
	return text and text:find("%S") and #text <= limit and not text:find("%c")
end

local function notice_text()
	local notice = state and state.maintenance
	local remaining = notice and notice.due - os.time()
	if remaining and remaining > 0 then
		local minutes = math.ceil(remaining / 60)
		return "Maintenance in " .. minutes .. (minutes == 1 and " minute: " or " minutes: ") .. notice.text
	end
end

local function announce(text)
	local message = autil.info(text)
	local entities = cm:getEntities()
	for i = 0, entities:size() - 1 do
		local client = entities[i]:asClient()
		if client and client:getState() == adchpp.Entity_STATE_NORMAL then client:send(message) end
	end
end

local remind_at
local function arm_reminder()
	local notice = state and state.maintenance
	remind_at = notice and notice.due - 300 or nil
	if remind_at and remind_at <= os.time() then remind_at = nil end
end

command("maint", "show planned downtime; operators can use 'in 30m reason' or 'cancel'", function(c, args)
	if not available(c) then return end
	if args == "" then
		autil.reply(c, notice_text() or "No maintenance is scheduled.")
		return
	end
	if not access.is_op(c) then
		autil.reply(c, "Only operators can change a maintenance notice.")
		return
	end
	local candidate = copy(state)
	if args == "cancel" then
		if not notice_text() then autil.reply(c, "No maintenance is scheduled.") return end
		candidate.maintenance = nil
	else
		local count, unit, reason = args:match("^in (%d+)([mh]) +(.+)$")
		local minutes = tonumber(count) and tonumber(count) * (unit == "h" and 60 or 1)
		if not minutes or minutes < 1 or minutes > 10080 or not valid_text(reason, 200) then
			autil.reply(c, "Use +maint in 30m reason, +maint in 2h reason, or +maint cancel (up to 7 days).")
			return
		end
		candidate.maintenance = { due = os.time() + minutes * 60, text = reason }
	end
	if save(c, candidate) then
		arm_reminder()
		announce(notice_text() or "Scheduled maintenance cancelled.")
	end
end)

arm_reminder()
local cancel_timer = adchpp.getSM():addTimedJob(10000, function()
	if remind_at and remind_at <= os.time() then
		remind_at = nil
		local text = notice_text()
		if text then announce(text) end
	end
end)
autil.on_unloading("community", cancel_timer)

local login = cm:signalState():connect(function(entity)
	if entity:getState() == adchpp.Entity_STATE_NORMAL and entity:asClient() then
		local text = "Type +start for the member guide."
		local notice = notice_text()
		autil.reply(entity, notice and (text .. "\n" .. notice) or text)
	end
end)
autil.on_unloading("community", function() login:disconnect() end)

command("report", "nick reason - send a private report to the operators", function(c, args)
	local nick, reason = args:match("^(%S+) +(.+)$")
	if not valid_text(nick, 64) or not valid_text(reason, 500) then
		autil.reply(c, "Use +report nick reason (up to 500 bytes).")
		return
	end
	if not available(c) then return end
	local cid, now = c:getCID():toBase32(), os.time()
	local oldest_closed
	for i, r in ipairs(state.reports) do
		if r.cid == cid and now - r.time < 300 then
			autil.reply(c, "Please wait five minutes between reports.")
			return
		end
		if r.closed and now - r.time >= 300 and not oldest_closed then oldest_closed = i end
	end
	if #state.reports >= max_reports and not oldest_closed then
		autil.reply(c, "The report queue is full. Please contact an operator directly.")
		return
	end
	local candidate = copy(state)
	if #candidate.reports >= max_reports then table.remove(candidate.reports, oldest_closed) end
	candidate.last_id = candidate.last_id + 1
	table.insert(candidate.reports, { id = candidate.last_id, time = now, cid = cid,
		reporter = c:getField("NI"), subject = nick, reason = reason, notes = {} })
	if save(c, candidate) then autil.reply(c, "Report #" .. candidate.last_id .. " received by the hub.") end
end, nil, { params = { autil.ucmd_line("Nick"), autil.ucmd_line("Reason") } })

local function list_reports(c, page)
	local open = {}
	for _, r in ipairs(state.reports) do
		if not r.closed then table.insert(open, r) end
	end
	if #open == 0 then autil.reply(c, "No open reports.") return end
	local pages = math.ceil(#open / page_size)
	if page < 1 or page > pages then autil.reply(c, "Choose a page from 1 to " .. pages .. ".") return end
	local lines = { "Open reports (page " .. page .. "/" .. pages .. ")" }
	for i = (page - 1) * page_size + 1, math.min(page * page_size, #open) do
		local r = open[i]
		table.insert(lines, "#" .. r.id .. " " .. r.subject .. " - " .. (r.owner or "unclaimed"))
	end
	autil.reply(c, table.concat(lines, "\n"))
end

local queue_help = "[list [page] / show ID / claim ID / note ID text / close ID] - manage private reports"
command("modqueue", queue_help, function(c, args)
	if not available(c) then return end
	if args == "" or args == "list" then list_reports(c, 1) return end
	local page = args:match("^list +(%d+)$")
	if page then list_reports(c, tonumber(page)) return end
	local action, number, note = args:match("^(%a+) +(%S+)%s*(.*)$")
	local id = number and number:match("^%d+$") and tonumber(number)
	if not id or (action ~= "note" and note ~= "") then autil.reply(c, "+modqueue " .. queue_help) return end
	for i, r in ipairs(state.reports) do
		if r.id == id then
			local nick = c:getField("NI")
			if action == "show" then
				local lines = { "Report #" .. id .. " by " .. r.reporter .. " about " .. r.subject,
					os.date("!%Y-%m-%d %H:%M UTC", r.time) .. " - " .. r.reason,
					"Assigned to: " .. (r.owner or "unclaimed"), "Closed by: " .. (r.closed or "-") }
				for _, entry in ipairs(r.notes) do table.insert(lines, entry) end
				autil.reply(c, table.concat(lines, "\n"))
				return
			end
			if r.closed then autil.reply(c, "This report is closed.") return end
			local candidate = copy(state)
			local edit = candidate.reports[i]
			if action == "claim" then
				if r.owner then autil.reply(c, "Already claimed by " .. r.owner .. ".") return end
				edit.owner = nick
			elseif action == "close" then
				edit.closed = nick
			elseif action == "note" then
				if #r.notes >= 10 or not valid_text(note, 300) then
					autil.reply(c, "Each report allows 10 notes of up to 300 bytes.")
					return
				end
				table.insert(edit.notes, nick .. ": " .. note)
			else
				autil.reply(c, "+modqueue " .. queue_help)
				return
			end
			if save(c, candidate) then autil.reply(c, "Updated report #" .. id .. ".") end
			return
		end
	end
	autil.reply(c, "Unknown report ID.")
end, access.is_op)
