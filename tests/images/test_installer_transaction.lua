-- Exercise the production adapter and transaction with an in-memory filesystem.
local root = arg[1]
package.preload.lfs = function() return {} end
package.preload["jive.utils.log"] = function()
    return {logger=function() return {info=function() end,warn=function() end} end}
end
package.preload["applets.StandaloneBase.InstallerTransaction"] = function()
    return dofile(root .. "/applet/InstallerTransaction.lua")
end
local compat = dofile(root .. "/applet/InstallerCompat.lua")
local ACTIVE = "/applets"
local checksum = string.rep("a", 40)

local function scenario(kind)
    local nodes = {[ACTIVE]={mode="directory"}, [ACTIVE.."/A"]={mode="directory"},
        [ACTIVE.."/A/Meta.lua"]={mode="file",data="original"}}
    local requests, renames, stored, rebooted, shown = 0, 0, false, false, nil
    local fs = {}
    fs.attributes=function(path,key) local a=nodes[path]; return key and a and a[key] or a end
    fs.symlinkattributes=fs.attributes
    fs.mkdir=function(path)
        if nodes[path] or not nodes[path:match("^(.*)/[^/]+$")] then return nil end
        nodes[path]={mode="directory"}; return true
    end
    fs.rmdir=function(path) nodes[path]=nil; return true end
    fs.dir=function(path)
        local names={".",".."}
        for name in pairs(nodes) do
            if name:sub(1,#path+1)==path.."/" and not name:sub(#path+2):find("/",1,true) then
                names[#names+1]=name:sub(#path+2)
            end
        end
        local i=0;return function() i=i+1;return names[i] end
    end
    local ops={}
    ops.remove=function(path) nodes[path]=nil;return true end
    ops.rename=function(from,to)
        renames=renames+1
        if kind=="rename-failure" and renames==2 then return nil end
        if not nodes[from] or nodes[to] then return nil end
        local moved={}
        for path,a in pairs(nodes) do
            if path==from or path:sub(1,#from+1)==from.."/" then moved[path]=a end
        end
        for path,a in pairs(moved) do nodes[path]=nil;nodes[to..path:sub(#from+1)]=a end
        return true
    end
    local files={open=function(path,mode)
        if path=="/proc/mounts" then return {lines=function() return function() end end,close=function() end} end
        assert(mode=="wb")
        nodes[path]={mode="file",data=""}
        return {write=function(self,chunk) nodes[path].data=nodes[path].data..chunk;return self end,
            close=function() return true end}
    end}
    local timerCallback, instance
    local api={jnt={}}
    api.sha1={new=function()
        local content=""
        return {update=function(_,chunk) content=content..chunk end,
            digest=function() return content=="good" and checksum or string.rep("b",40) end}
    end}
    api.zip={filter=function() return {} end}
    api.ltn12={sink={chain=function(_,sink)
        local begun=false
        return function(chunk)
            if chunk then
                if not begun then sink({filename=kind=="bad-zip" and "../escape" or "Meta.lua"});begun=true end
                return sink(chunk)
            end
            return sink(nil)
        end
    end}}
    api.Timer=function(_,callback)
        timerCallback=callback
        return {start=function() end,stop=function() timerCallback=nil end}
    end
    api.RequestHttp=function(sink)
        return {sink=sink,getURI=function() return {host="offline.invalid",port=80} end}
    end
    api.SocketHttp=function()
        return {fetch=function(_,request)
            requests=requests+1
            assert(nodes[ACTIVE.."/A/Meta.lua"].data=="original", "old applet removed before verification")
            if kind=="timeout" then return end
            request.sink((kind=="checksum" or (kind=="second-checksum" and requests==2)) and "tampered" or "good")
            if kind=="network" then request.sink(nil,"connection lost") else request.sink(nil) end
            request.sink("late callback") -- Must not change a finished transaction.
        end}
    end
    instance={appletdir=ACTIVE,toremove={A=1},todownload={A={url="http://offline.invalid",sha=checksum}},
        appletInstallerMenu=function() end,_remove=function() error("stock removal must be deferred") end,
        _download=function() error("stock double download must not run") end,_zipSink=function() end,
        _finished=function() stored=true;rebooted=true end,
        task={yield=function() assert(timerCallback);timerCallback() end}}
    if kind=="remove-only" then instance.todownload={} end
    if kind=="second-checksum" then
        nodes[ACTIVE.."/B"]={mode="directory"}
        nodes[ACTIVE.."/B/Meta.lua"]={mode="file",data="original"}
        instance.toremove.B=1
        instance.todownload.B={url="http://offline.invalid",sha=checksum}
    end
    if kind=="existing-transaction" then nodes[ACTIVE.."/.standalonebase-install"]={mode="directory"} end
    assert(compat.apply(instance,{fs=fs,io=files,os=ops,api=api,showError=function(message) shown=message end}))
    instance:_remove()
    assert(nodes[ACTIVE.."/A/Meta.lua"].data=="original")
    instance:_download();instance:_finished()
    if kind=="success" then
        assert(nodes[ACTIVE.."/A/Meta.lua"].data=="good" and requests==1 and stored and rebooted)
    elseif kind=="remove-only" then
        assert(not nodes[ACTIVE.."/A"] and requests==0 and stored and rebooted)
    else
        assert(nodes[ACTIVE.."/A/Meta.lua"].data=="original", kind)
        assert(not stored and not rebooted and shown, kind)
        if kind=="second-checksum" then assert(nodes[ACTIVE.."/B/Meta.lua"].data=="original") end
    end
    if kind~="existing-transaction" then assert(not nodes[ACTIVE.."/.standalonebase-install"],kind) end
end
for _,kind in ipairs({"success","checksum","second-checksum","network","bad-zip","timeout","rename-failure","remove-only","existing-transaction"}) do
    scenario(kind)
end
print("single-download verification, deferred replacement, failure rollback, timeout and removal tests passed")
