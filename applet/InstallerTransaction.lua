-- Verify the exact stream being extracted, then replace applet directories.
-- Originals stay in the transaction directory until every rename succeeds.
local M = {}

function M.run(self, options)
    local fs = options.fs
    local ops = options.os or os
    local function attr(path)
        return (fs.symlinkattributes or fs.attributes)(path)
    end
    local function erase(path)
        local a = attr(path)
        if not a then return true end
        if a.mode == "directory" then
            for name in fs.dir(path) do
                if name ~= "." and name ~= ".." then
                    if not erase(path .. "/" .. name) then return false end
                end
            end
            return fs.rmdir(path)
        end
        return ops.remove(path)
    end
    local root = self.appletdir:gsub("/+$", "")
    local transaction = root .. "/.standalonebase-install"
    local names, seen = {}, {}
    local function fail(message, keep)
        self._standaloneInstallerError = tostring(message)
        self.fetched = true
        if not keep and attr(transaction) then
            local ok, result = pcall(erase, transaction)
            if not ok or not result then
                self._standaloneInstallerError = self._standaloneInstallerError .. "; cleanup required: " .. transaction
            end
        end
        return nil, self._standaloneInstallerError
    end
    if not attr(root) or attr(root).mode ~= "directory" then return fail("Unsafe applet root", true) end
    if attr(transaction) then return fail("Recover the previous installer transaction at " .. transaction, true) end
    for _, set in ipairs({self.toremove or {}, self.todownload or {}}) do
        for name in pairs(set) do
            if type(name) ~= "string" or not name:match("^[%w_]+$") then return fail("Invalid applet name", true) end
            if not seen[name] then names[#names+1] = name; seen[name] = true end
            local a = attr(root .. "/" .. name)
            if a and a.mode ~= "directory" then return fail("Unsafe applet destination: " .. name, true) end
        end
    end
    table.sort(names)
    if #names == 0 then return true end
    if not fs.mkdir(transaction) then return fail("Cannot create installer staging directory", true) end
    local api = options.api
    if not api then
        local ok, result = pcall(function() return {
            RequestHttp=require("jive.net.RequestHttp"), SocketHttp=require("jive.net.SocketHttp"),
            zip=require("zipfilter"), ltn12=require("ltn12"), sha1=require("sha1"),
            Timer=require("jive.ui.Timer"), jnt=jnt,
        } end)
        if not ok then return fail(result) end
        api = result
    end
    for _, name in ipairs(names) do
        local entry = (self.todownload or {})[name]
        if entry then
            if type(entry.sha) ~= "string" or #entry.sha ~= 40 or not entry.sha:match("^%x+$") then
                return fail("Missing or invalid package checksum: " .. name)
            end
            local staged = transaction .. "/" .. name .. ".new"
            if not fs.mkdir(staged) then return fail("Cannot stage " .. name) end
            local hasher = api.sha1:new()
            local extract = api.ltn12.sink.chain(api.zip.filter(), self:_zipSink(staged))
            local done, failure, size = false, nil, 0
            local function abort(message)
                failure = tostring(message); done = true; self.fetched = true
                if self._standaloneInstallerCloseMember then pcall(self._standaloneInstallerCloseMember) end
                return nil, failure
            end
            local function sink(chunk, err)
                if done then return nil, failure end
                if err then return abort(err) end
                if chunk then
                    size = size + #chunk
                    if size > 32 * 1024 * 1024 then return abort("Package exceeds download size bound") end
                    hasher:update(chunk)
                elseif hasher:digest():lower() ~= entry.sha:lower() then
                    return abort("Package checksum mismatch: " .. name)
                end
                local ok, result, message = pcall(extract, chunk)
                if not ok or (chunk and not result) or message then return abort(message or result or "ZIP extraction failed") end
                if not chunk then done = true; self.fetched = true end
                return result
            end
            self.fetched = false
            local timer = api.Timer(60000, function() abort("Package download timed out: " .. name) end, true)
            timer:start()
            local ok, message = pcall(function()
                local request = api.RequestHttp(sink, "GET", entry.url, {stream=true})
                local uri = request:getURI()
                api.SocketHttp(api.jnt, uri.host, uri.port, uri.host):fetch(request)
            end)
            if not ok then abort(message) end
            -- Do not wrap this loop in pcall: stock Lua 5.1 cannot yield across it.
            while not done do self.task:yield() end
            timer:stop()
            if failure or self._standaloneInstallerError then return fail(failure or self._standaloneInstallerError) end
            self._standaloneInstallerCompleted[name] = true
        end
    end
    local moved, installed = {}, {}
    local ok, message = pcall(function()
        for _, name in ipairs(names) do
            local destination = root .. "/" .. name
            if attr(destination) then
                assert(ops.rename(destination, transaction .. "/" .. name .. ".old"), "Cannot preserve " .. name)
                moved[#moved+1] = name
            end
            if (self.todownload or {})[name] then
                assert(ops.rename(transaction .. "/" .. name .. ".new", destination), "Cannot install " .. name)
                installed[#installed+1] = name
            end
        end
    end)
    if not ok then
        local restored = true
        for i = #installed, 1, -1 do
            local name = installed[i]
            if not ops.rename(root .. "/" .. name, transaction .. "/" .. name .. ".new") then restored = false end
        end
        for i = #moved, 1, -1 do
            local name = moved[i]
            if attr(root .. "/" .. name) or not ops.rename(transaction .. "/" .. name .. ".old", root .. "/" .. name) then restored = false end
        end
        return fail(message .. (restored and " (originals restored)" or "; recover originals at " .. transaction), not restored)
    end
    local cleaned, result = pcall(erase, transaction)
    if not cleaned or not result then
        -- Installation committed; leave originals for manual cleanup. Do not
        -- claim failure and encourage replay of a completed replacement.
        self._standaloneInstallerCleanupWarning = transaction
    end
    return true
end
return M
