local root=arg[1]
local requests, encoded, serial = {}, {}, 0
local now, active, calls, current, unavailable, failStart
package.preload["jive.ui.Framework"]=function() return {getTicks=function() return now end} end
package.preload["jive.net.SocketHttp"]=function() return function() error("inject socket") end end
package.preload["jive.net.RequestHttp"]=function()
    return function(callback,method,path,options) return {callback=callback,method=method,path=path,options=options} end
end
local function encode(value)
    serial=serial+1; local key="json-"..serial; encoded[key]=value; return key
end
package.preload.json=function() return {encode=encode,decode=function(value) return assert(encoded[value]) end} end
local Bridge=assert(loadfile(root.."/applet/LocalPlaybackBridge.lua"))()
local function copy(value)
    local result={}; for k,v in pairs(value) do result[k]=v end; return result
end
local function same(a,b) return a and b and a.boot_id==b.boot_id and a.session_id==b.session_id and a.generation==b.generation end
local manager={callService=function(self,name,value)
    calls[#calls+1]={name=name,value=value and copy(value)}
    if unavailable then return nil end
    if name=="playStandaloneFile" then
        if failStart then return {success=false,error=failStart} end
        current=copy(value); current.success=true; current.state="buffering"; current.position_ms=0
    elseif name=="getStandaloneFileStatus" then
        if not current or (value and not same(value,current)) then return {success=false,error="stale_session"} end
    elseif name=="controlStandaloneFile" then
        if not same(value,current) then return {success=false,error="stale_session"} end
        if value.action=="stop" then current.state="stopped"
        elseif value.action=="pause" then current.state="paused"
        elseif value.action=="play" then current.state="playing" end
    else error("arbitrary service dispatch: "..name) end
    return copy(current)
end}
local function new()
    now=0; active=false; calls={}; requests={}; current=nil; unavailable=false; failStart=nil
    return Bridge.new({manager=manager,now=function() return now end,marker=function() return active end,
        capability=function() return string.rep("a",64) end,
        socket=function() return {fetch=function(self,r) requests[#requests+1]=r end,close=function(self) self.closed=true end} end})
end
local function response(r,value)
    r.callback(encode(value)); r.callback(nil,nil)
end
local function command(seq,action,generation,boot)
    return {boot_id=boot or "boot",session_id="session-"..(generation or 1),generation=generation or 1,
        sequence=seq,action=action or "start",lease_ms=30000,
        audio_url="http://192.168.1.12:12345/s/token/audio.mp3",format="mp3",
        track={title="Title",artist="Artist",album="Album",duration_ms=0,artwork_url=""}}
end
local function fetch(b,batch,boot)
    b:tick(); local r=requests[#requests]
    assert(r.method=="GET" and r.path=="/api/internal/local-playback/commands")
    response(r,{api_version=1,boot_id=boot or "boot",commands=batch})
end
local function event(b)
    b:tick(); local r=requests[#requests]
    assert(r.method=="POST" and r.path=="/api/internal/local-playback/events")
    local wire=r.options.t_bodySource(); assert(wire and r.options.t_bodySource()==nil)
    assert(tonumber(r.options.headers["Content-Length"])==#wire)
    assert(#r.options.headers["X-Remote-Capability"]==64)
    return r,encoded[wire]
end

-- Idle has no socket/HTTP activity; marker starts an immediate independent GET.
local b=new()
for i=0,8 do now=i*250; b:tick() end
assert(#requests==0)
active=true; fetch(b,{command(1)})
b:tick(); assert(#calls==1 and calls[1].name=="playStandaloneFile")
local play=calls[1].value
assert(play.api_version==1 and play.track.title=="Title" and play.track.artist=="Artist" and play.track.album=="Album")
assert(play.track.duration_ms==nil and play.track.artwork_url==nil and play.sequence==nil and play.action==nil)
local r,e=event(b); assert(e.sequence==1 and e.state=="buffering")
response(r,{ok=true}); r.callback(encode({error="bad"}))
assert(not b.pending and not b.busy)
-- A lost ack causes a repeated fetch, never a repeated Play side effect.
now=3000; fetch(b,{command(1)})
b:tick(); assert(calls[#calls].name=="getStandaloneFileStatus")
r,e=event(b); response(r,{ok=true})
local plays=0; for _,c in ipairs(calls) do if c.name=="playStandaloneFile" then plays=plays+1 end end
assert(plays==1)
-- Pause/resume are structured services and require authoritative responses.
now=4000; fetch(b,{command(2,"pause")}); b:tick(); r,e=event(b)
assert(e.state=="paused" and calls[#calls].value.action=="pause"); response(r,{ok=true})
now=5000; fetch(b,{command(3,"play")}); b:tick(); r,e=event(b)
assert(e.state=="playing"); response(r,{ok=true})
-- Progress posts are coalesced to once per second, and all transport is serial.
local progress=0
for i=1,12 do
    now=5000+i*250; b:tick()
    if b.busy then
        local req=requests[#requests]
        if req.method=="GET" then response(req,{api_version=1,boot_id="boot",commands={}})
        else
            local value=encoded[req.options.t_bodySource()]
            if value.sequence==0 then progress=progress+1 end
            response(req,{ok=true})
        end
    end
end
assert(progress>=1 and progress<=3)
active=false; local count=#requests
for i=1,8 do now=now+250; b:tick() end
assert(#requests==count)

-- Remaining lease subtracts time spent in flight. No delayed Play can get a
-- new 30-second lease. An expired delivery performs only an owner-guarded Stop.
b=new(); active=true; b:tick(); r=requests[1]; now=500
local short=command(1); short.lease_ms=1000
response(r,{api_version=1,boot_id="boot",commands={short}})
b:tick(); assert(calls[1].value.lease_ms==500)
b=new(); active=true; b:tick(); r=requests[1]; now=1500
response(r,{api_version=1,boot_id="boot",commands={short}})
b:tick(); assert(calls[1].name=="controlStandaloneFile" and calls[1].value.action=="stop")
r,e=event(b); assert(e.terminal_reason=="expired"); response(r,{ok=true})

-- New boot stops the old tuple, discards its delivery cache, then starts new.
b=new(); active=true; fetch(b,{command(1)}); b:tick(); r,e=event(b); response(r,{ok=true})
now=1000; fetch(b,{command(1,"start",1,"new-boot")},"new-boot")
assert(calls[#calls].name=="controlStandaloneFile" and calls[#calls].value.boot_id=="boot")
b:tick(); r,e=event(b); assert(e.boot_id=="new-boot"); response(r,{ok=true})
-- An old Stop cannot stop a successor, even when old history was evicted.
now=2000; fetch(b,{command(2,"stop",1,"new-boot"),command(3,"start",2,"new-boot")},"new-boot")
b:tick(); r,e=event(b); response(r,{ok=true})
b:tick(); r,e=event(b); response(r,{ok=true})
now=3000; fetch(b,{command(4,"stop",1,"new-boot")},"new-boot")
b:tick(); r,e=event(b); assert(e.state=="stopped" and current.generation==2 and current.state=="buffering"); response(r,{ok=true})

-- Missing services report a failed start, but never acknowledge an undelivered
-- Stop: keep retrying Stop until Radio is available (or already relinquished).
b=new(); active=true; failStart="wrong_source"; fetch(b,{command(1)}); b:tick()
r,e=event(b); assert(e.state=="failed" and e.terminal_reason=="wrong_source"); response(r,{ok=true})
now=1000; unavailable=true; fetch(b,{command(2,"stop")}); b:tick()
assert(not b.pending and b.index==1)
local before=#requests; b:tick(); assert(#requests==before)
unavailable=false; b:tick(); r,e=event(b); assert(e.state=="stopped"); response(r,{ok=true})

-- Timeout closes the independent socket and makes all late callbacks inert.
b=new(); active=true; fetch(b,{command(1)}); b:tick(); r,e=event(b)
local oldSocket=b.http; local oldPending=b.pending
now=5000; b:tick(); local retry=requests[#requests]
assert(oldSocket.closed and retry~=r and b.pending==oldPending and b.busy)
response(r,{ok=true}); assert(b.busy and b.pending==oldPending)
response(retry,{ok=true}); assert(not b.busy and not b.pending)
b:stop(); assert(b.stopped and calls[#calls].value.action=="stop")
response(retry,{ok=true}); before=#requests; b:tick(); assert(#requests==before)

-- Malformed/obsolete envelopes cannot call Radio; tick rollover preserves the
-- one-second fetch rate. Capability absence produces no HTTP request.
b=new(); active=true; fetch(b,{command(1,"start",1,"other")}); b:tick(); assert(#calls==0)
b=new(); active=true; b.capability=function() return nil end; b:tick(); assert(#requests==0)
b=new(); active=true; now=4294967200; fetch(b,{})
now=100; b:tick(); assert(#requests==1)
now=1000; b:tick(); assert(#requests==2)

-- Observe an existing Radio owner after a Base bridge restart, with no replay.
b=new(); active=true
current=command(1); current.success=true; current.state="playing"; current.position_ms=123
fetch(b,{})
assert(b.active and b.active.session_id==current.session_id)
now=250; b:tick(); r,e=event(b)
assert(e.state=="playing" and e.sequence==0 and e.position_ms==123); response(r,{ok=true})
for _,call in ipairs(calls) do assert(call.name~="playStandaloneFile") end

-- FLAC, known duration/cover, and natural completion survive the service bridge.
b=new(); active=true
local tagged=command(1); tagged.format="flac"; tagged.track.duration_ms=180000
tagged.track.artwork_url="http://192.168.1.12:12345/s/token/cover.jpg"
fetch(b,{tagged}); b:tick()
assert(calls[1].value.format=="flac" and calls[1].value.track.duration_ms==180000)
assert(calls[1].value.track.artwork_url==tagged.track.artwork_url)
r,e=event(b); response(r,{ok=true})
current.state="completed"; current.position_ms=180000; current.terminal_reason="completed"
now=250; b:tick(); r,e=event(b)
assert(e.state=="completed" and e.sequence==0 and e.position_ms==180000)
response(r,{ok=true}); active=false; b:tick(); assert(not b.active)

-- The existing remote timer checks playback before its screen-marker return.
package.preload["applets.StandaloneBase.Platform"]=function() return {detect=function() return {name="fab4"} end} end
package.preload["loop.simple"]=function() return {class=function() end} end
for _,name in ipairs({"Event","Timer","Surface"}) do package.preload["jive.ui."..name]=function() return {} end end
local fw=require("jive.ui.Framework"); fw.constants=function() end
local realio=io; io={open=function() return nil end}
local remote=assert(loadfile(root.."/applet/RemoteBridge.lua"))("local_playback_remote_test")
io=realio
local ticks=0
remote.tick({localPlayback={tick=function() ticks=ticks+1 end}})
assert(ticks==1 and remote.require==nil)
print("local-playback-bridge: idle isolation, async bodies, retries, controls, lease, progress, boot, stale Stop, timeout and rollover passed")
