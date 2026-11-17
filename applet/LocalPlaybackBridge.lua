-- Independent, capability-authenticated playback channel. No screen lease,
-- navigation injection, framebuffer capture or timer of its own.
local Framework = require("jive.ui.Framework")
local SocketHttp = require("jive.net.SocketHttp")
local RequestHttp = require("jive.net.RequestHttp")
local json = require("json")
local manager, network = appletManager, jnt
local log
do
    local ok, logging = pcall(require,"jive.utils.log")
    if ok then log = logging.logger("StandaloneBase.localplayback") end
end
local M = {}
M.__index = M
local MARKER = "/tmp/standalonebase/local-playback-active"
local CAPABILITY = "/mnt/storage/standalonebase/remote.capability"
local SETTINGS = "/mnt/storage/standalonebase/settings.conf"
local terminal = {completed=true, stopped=true, failed=true, preempted=true, expired=true}
local states = {accepted=true, buffering=true, playing=true, paused=true,
    completed=true, stopped=true, failed=true, preempted=true, expired=true}
-- Force floating literals: stock SqueezePlay INT32 Lua wraps large integer literals.
local function elapsed(now, since) return (now-since)%4294967296.0 end
local function read(path)
    local f=io.open(path,"r"); if not f then return nil end
    local line=f:read("*l"); f:close(); return line
end
local function present()
    local f=io.open(MARKER,"r"); if not f then return false end
    f:close(); return true
end
local function port()
    local f=io.open(SETTINGS,"r"); if not f then return 80 end
    for line in f:lines() do
        local value=line:match("^port=(%d+)$")
        if value then f:close(); return tonumber(value) or 80 end
    end
    f:close(); return 80
end
local function integer(n, min) return type(n)=="number" and n>=min and n<=9007199254740991.0 and n==math.floor(n) end
local function id(s) return type(s)=="string" and #s>0 and #s<=64 and not s:find("[^%w_.%-]") end
local function tuple(s) return type(s)=="table" and id(s.boot_id) and id(s.session_id) and integer(s.generation,1) end
local function identity(s) return {boot_id=s.boot_id,session_id=s.session_id,generation=s.generation} end
local function same(a,b) return tuple(a) and tuple(b) and a.boot_id==b.boot_id and a.session_id==b.session_id and a.generation==b.generation end

function M.new(options)
    options=options or {}
    return setmetatable({manager=options.manager or manager, now=options.now or function() return Framework:getTicks() end,
        marker=options.marker or present, capability=options.capability or function() return read(CAPABILITY) end,
        socket=options.socket or function() return SocketHttp(network,"127.0.0.1",port(),"StandaloneBaseLocalPlayback") end,
        token=0, seen={}},M)
end

function M:_diagnostic(message)
    local now=self.now()
    if log and (not self.lastDiagnostic or elapsed(now,self.lastDiagnostic)>=5000) then
        self.lastDiagnostic=now
        log:warn("Local playback bridge: ",message)
    end
end

function M:_request(method,path,payload,callback)
    local capability=self.capability()
    if type(capability)~="string" or #capability<32 then self:_diagnostic("capability unavailable"); return false end
    self.http=self.http or self.socket()
    self.token=self.token+1
    local token=self.token
    local body=payload and json.encode(payload) or nil
    local sent,delivered=false,false
    self.busy=true; self.requestAt=self.now()
    -- Stock SocketHttp emits Content-Length for POST from t_bodySource.
    -- Supplying it again emits a second wire header, rejected by the API.
    local request=RequestHttp(function(data,err,responseRequest)
        if self.stopped or token~=self.token or delivered or (not data and not err) then return end
        delivered=true; self.busy=false
        local ok,decoded=false,nil
        if not err and type(data)=="string" and #data<=48000 then ok,decoded=pcall(json.decode,data) end
        -- Stock RequestHttp discards non-200 bodies and calls (nil,error,self).
        -- Read its status instead of depending on JSON reaching the sink.
        local status
        if responseRequest and type(responseRequest.t_getResponseStatus)=="function" then
            local valid,code=pcall(responseRequest.t_getResponseStatus,responseRequest)
            if valid then status=code end
        end
        if not ok or type(decoded)~="table" then
            self:_diagnostic("response rejected: method="..method.." status="..tostring(status).." data="..type(data).." error="..tostring(err~=nil))
        end
        callback(ok and type(decoded)=="table" and decoded or nil,status)
    end,method,path,{headers={Connection="close",["X-Remote-Capability"]=capability,
        ["Content-Type"]="application/json"},
        t_bodySource=body and function() if not sent then sent=true; return body end end or nil})
    local ok=pcall(function() self.http:fetch(request) end)
    if not ok then self.busy=false; self:_diagnostic("request dispatch failed"); return false end
    return true
end

function M:_service(name,request)
    local ok,value=pcall(function() return self.manager:callService(name,request) end)
    if ok and type(value)=="table" then return value end
    return {success=false,error="bridge_unavailable"}
end

function M:_event(value,command)
    local event=identity(command)
    event.sequence=command.sequence or 0
    if value.success and same(value,command) and states[value.state] and integer(value.position_ms or 0,0) then
        event.state=value.state; event.position_ms=value.position_ms or 0
        if terminal[value.state] then event.terminal_reason=value.terminal_reason or value.state end
        if integer(value.seek_sequence,1) and
            (value.seek_state=="pending" or value.seek_state=="applied" or value.seek_state=="failed") then
            event.seek_sequence=value.seek_sequence
            event.seek_state=value.seek_state
        end
    else
        event.state="failed"; event.position_ms=0
        local reason=value.error
        event.terminal_reason=type(reason)=="string" and #reason<=31 and reason:match("^[%w_.%-]+$") and reason or "bridge_unavailable"
    end
    return event
end

function M:_control(request)
    local value=self:_service("controlStandaloneFile",request)
    if not value.success and value.error=="stale_session" then
        -- Radio rejects controls on a terminal owner. Preserve that owner's
        -- actual completion/stop/preemption cause rather than invent failure.
        local status=self:_service("getStandaloneFileStatus",identity(request))
        if status.success and same(status,request) and terminal[status.state] then return status end
    end
    return value
end

function M:_execute(command)
    local request=identity(command)
    local action=command.action
    local value
    if action~="stop" then
        local lease=command.lease_ms-elapsed(self.now(),self.fetchedAt)
        if lease<=0 then
            request.action="stop"; self:_service("controlStandaloneFile",request)
            return self:_event({success=false,error="expired"},command)
        end
        if action=="start" then
            request.api_version=1; request.lease_ms=lease
            request.audio_url=command.audio_url; request.format=command.format
            local track=command.track or {}
            request.track={title=track.title,artist=track.artist,album=track.album}
            if track.duration_ms and track.duration_ms>0 then request.track.duration_ms=track.duration_ms end
            if track.artwork_url and track.artwork_url~="" then request.track.artwork_url=track.artwork_url end
            value=self:_service("playStandaloneFile",request)
            self.active=identity(command)
        else
            request.action=action
            if action=="heartbeat" then request.lease_ms=lease end
            if action=="seek" then
                request.target_ms=command.target_ms
                request.seek_sequence=command.sequence
            end
            value=self:_control(request)
            if action=="seek" and not value.success then
                local status=self:_service("getStandaloneFileStatus",identity(command))
                if status.success and same(status,command) then
                    status.seek_sequence=command.sequence
                    status.seek_state="failed"
                    value=status
                end
            end
        end
    else
        request.action="stop"
        value=self:_control(request)
        -- An owner-guarded Stop for an evicted/preempted tuple is already done.
        if not value.success and value.error=="stale_session" then
            value=identity(command); value.success=true; value.state="stopped"; value.position_ms=0
        end
        if not value.success or not terminal[value.state] then return nil end
    end
    return self:_event(value,command)
end

function M:_fetch()
    local started=self.now()
    self.lastFetch=started
    self:_request("GET","/api/internal/local-playback/commands",nil,function(response)
        if not response or response.api_version~=1 or not id(response.boot_id) or type(response.commands)~="table" or #response.commands>4 then self:_diagnostic("command envelope rejected"); return end
        if self.boot and self.boot~=response.boot_id then
            if self.active then local old=identity(self.active); old.action="stop"; self:_service("controlStandaloneFile",old) end
            self.active=nil; self.seen={}
        end
        local retained={}
        for _, command in ipairs(response.commands) do
            if not tuple(command) or command.boot_id~=response.boot_id or not integer(command.sequence,1) or
                (command.action~="start" and command.action~="pause" and command.action~="play" and command.action~="stop" and command.action~="heartbeat" and command.action~="seek") or
                (command.action=="seek" and (not integer(command.target_ms,0) or command.target_ms>2147483647)) or
                not integer(command.lease_ms,0) or command.lease_ms>30000 then self:_diagnostic("command fields rejected: tuple="..tostring(tuple(command)).." boot="..tostring(command.boot_id==response.boot_id).." seq="..type(command.sequence)..":"..tostring(command.sequence).." gen="..type(command.generation)..":"..tostring(command.generation).." action="..type(command.action)..":"..tostring(command.action).." lease="..type(command.lease_ms)..":"..tostring(command.lease_ms).." sidlen="..tostring(type(command.session_id)=="string" and #command.session_id or -1)); return end
            retained[command.sequence]=self.seen[command.sequence]
        end
        self.boot=response.boot_id; self.seen=retained
        self.resync=false
        self.batch=response.commands; self.index=1; self.fetchedAt=started
        -- A restarted Base bridge may find an already-running Radio session
        -- whose Play was acknowledged before the restart. Recover observation
        -- without replaying Play or waiting for a laptop heartbeat.
        if not self.active and #response.commands==0 then
            local value=self:_service("getStandaloneFileStatus")
            if value.success and tuple(value) and value.boot_id==self.boot then self.active=identity(value) end
        end
    end)
end

function M:tick()
    if self.stopped then return end
    local now=self.now()
    if self.busy then
        if elapsed(now,self.requestAt)<5000 then return end
        self:_diagnostic("request timeout")
        self.token=self.token+1; self.busy=false
        local http=self.http; self.http=nil
        if http then pcall(function() http:close("Local playback timeout") end) end
    end
    if not self.marker() then
        self.markerObserved=nil
        self.pending=nil; self.batch=nil; self.active=nil; self.seen={}; self.lastFetch=nil; self.resync=false
        return
    end
    if not self.markerObserved then
        self.markerObserved=true
        if log then log:info("Local playback bridge: active marker observed") end
    end
    if self.pending then
        local pending=self.pending
        if pending.sequence==0 then
            if self.lastProgressPost and elapsed(now,self.lastProgressPost)<1000 then return end
            self.lastProgressPost=now
        end
        self:_request("POST","/api/internal/local-playback/events",pending,function(response,status)
            if status==409 or (response and response.error=="stale_session") then
                -- The ack may have succeeded before its response was lost, or
                -- this batch may have been cancelled/replaced. Fetch canonical
                -- commands before executing any more cached batch entries.
                self.pending=nil; self.batch=nil; self.resync=true
            elseif response and response.ok then self.pending=nil end
        end)
        return
    end
    if self.resync then
        if not self.lastFetch or elapsed(now,self.lastFetch)>=1000 then self:_fetch() end
        return
    end
    local command=self.batch and self.batch[self.index]
    if command then
        self.index=self.index+1
        local cached=self.seen[command.sequence]
        if cached then
            -- Refresh a repeated command's state; never replay its side effect.
            local value=self:_service("getStandaloneFileStatus",identity(command))
            self.pending=value.success and self:_event(value,command) or cached
            if cached.seek_sequence==command.sequence and cached.seek_state=="failed" and
                self.pending.seek_sequence~=command.sequence then
                self.pending.seek_sequence=cached.seek_sequence
                self.pending.seek_state=cached.seek_state
            end
        else
            self.pending=self:_execute(command)
            if not self.pending then self.index=self.index-1; return end
            self.seen[command.sequence]=self.pending
        end
        return
    end
    self.batch=nil
    local fetchDue=not self.lastFetch or elapsed(now,self.lastFetch)>=1000
    local statusDue=self.active and (not self.lastStatus or elapsed(now,self.lastStatus)>=1000)
    -- Alternate when both kinds of work are due. Giving either unconditional
    -- priority can starve the other when a successful request takes >=1 second.
    if fetchDue and (not statusDue or not self.statusTurn) then
        self.statusTurn=true; self:_fetch(); return
    end
    if statusDue then
        self.statusTurn=false
        self.lastStatus=now
        local value=self:_service("getStandaloneFileStatus",identity(self.active))
        if value.success then self.pending=self:_event(value,self.active) end
    end
end

function M:stop()
    if self.active then local request=identity(self.active); request.action="stop"; self:_service("controlStandaloneFile",request) end
    self.stopped=true; self.token=self.token+1
    if self.http then pcall(function() self.http:close("Standalone Base stopped") end) end
    self.http=nil; self.busy=false; self.pending=nil; self.batch=nil; self.seen={}
end
return M
