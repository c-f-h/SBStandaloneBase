package.path = arg[1] .. "/applet/?.lua;" .. package.path

local migration = require("ServerMigration")

local localServer = {id=migration.LOCAL_UUID}
local localPlayer = {isLocal=function() return true end,
    getSlimServer=function() return localServer end, getId=function() return "00:04:20:29:16:7f" end}
local orphan = {isLocal=function() return false end,
    getSlimServer=function() return nil end, getId=function() return "00:04:20:2a:56:81" end}
local saved = {serverUuid=migration.LOCAL_UUID,serverInit={ip="127.0.0.1"},
    playerId=orphan:getId(),currentPlayer=orphan:getId(),playerInit={model="baby"}}
assert(migration.localPlayerForOrphanSelection(saved,orphan,localPlayer)==localPlayer)
assert(migration.localPlayerForOrphanSelection(saved,localPlayer,localPlayer)==nil)
orphan.getSlimServer=function() return {id="external-lms"} end
assert(migration.localPlayerForOrphanSelection(saved,orphan,localPlayer)==nil)
orphan.getSlimServer=function() return nil end
orphan.config="needsServer"
assert(migration.localPlayerForOrphanSelection(saved,orphan,localPlayer)==nil)
orphan.config=nil
saved.serverUuid="external-lms"
assert(migration.localPlayerForOrphanSelection(saved,orphan,localPlayer)==nil)
saved.serverUuid=migration.LOCAL_UUID
saved.serverInit.ip="192.168.1.100"
assert(migration.localPlayerForOrphanSelection(saved,orphan,localPlayer)==nil)
saved.serverInit.ip="127.0.0.1"
saved.playerId="another-player"
assert(migration.localPlayerForOrphanSelection(saved,orphan,localPlayer)==nil)
saved.playerId=orphan:getId()
localServer.id="external-lms"
assert(migration.localPlayerForOrphanSelection(saved,orphan,localPlayer)==nil)
localServer.id=migration.LOCAL_UUID
assert(migration.localPlayerForOrphanSelection(saved,orphan,nil)==nil)
assert(migration.localPlayerForOrphanSelection(saved,nil,localPlayer)==nil)
saved.currentPlayer="a-different-selection"
assert(migration.localPlayerForOrphanSelection(saved,orphan,localPlayer)==nil)
saved.currentPlayer=orphan:getId()
saved.playerInit.model="touch"
assert(migration.localPlayerForOrphanSelection(saved,orphan,localPlayer)==nil)
saved.playerInit.model="baby"

-- Exercise the actual startup integration, including its one-time guard.
local file=assert(io.open(arg[1].."/applet/StandaloneBaseApplet.lua"))
local appletSource=file:read("*a");file:close()

-- Stock SlimServer can be disconnected while its Comet timer is still armed.
local cloudConnects=0
local cloudComet={active=true, retryPending=true}
cloudComet.disconnect=function(self) self.active=false end
cloudComet.reconnect_timer={stop=function() cloudComet.retryPending=false end}
local cloud={id="mysqueezebox.com", netstate="disconnected", comet=cloudComet,
    disconnect=function() end, connect=function() cloudConnects=cloudConnects+1 end,
    reconnect=function() cloudConnects=cloudConnects+1 end}
local lanConnects=0
local lan={id="external-lms", getName=function() return "mysqueezebox.com" end,
    connect=function() lanConnects=lanConnects+1 end}
local suppressSource=assert(appletSource:match("(local function suppressRetiredCloudServer%b().-)local function redirectBootstrapServer"))
local suppressed=0
local suppress, serverNew=assert(loadstring("local SlimServer,migrationLog,ServerMigration,CometReplay=...; "..suppressSource
    .." return suppressRetiredCloudServers,notify_serverNew"))(
    {iterate=function() return ipairs({cloud,lan}) end}, {info=function() suppressed=suppressed+1 end},
    migration, {bind=function() end})
suppress()
suppress()
cloud:connect()
cloud:reconnect()
lan:connect()
assert(cloudConnects==0 and not cloudComet.active and not cloudComet.retryPending)
assert(lanConnects==1 and suppressed==1)
local rediscovered={id="mysqueezebox.com", connect=function() cloudConnects=cloudConnects+1 end,
    disconnect=function() end}
serverNew({},rediscovered)
rediscovered:connect()
assert(cloudConnects==0 and suppressed==2)

-- A SqueezePlay-only restart must accept the already running Base service.
-- On first startup a foreign listener must still be detected and logged.
local initSource=assert(appletSource:match("(function init%b().-)function startServices"))
local initLocals=assert(appletSource:match("(local ipairs, pairs, math, pcall, string[^\n]*)"))
local checked, reports=0, {}
local platform={name="fab4",packageMatches=function() return true end,
    portConflicts=function() checked=checked+1;return {"tcp:9000"} end}
local function startWithBase(baseAlive)
    local loader=assert(loadstring(initLocals.."\nlocal started=false; "..initSource.." return init"))
    local reachedStartup={}
    local env={platform=platform, Platform=platform, SERVICES={{}, {exe="sbbase"}}, table=table,
        alive=function(service) assert(service.exe=="sbbase");return baseAlive end,
        migrationLog={error=function(_,...) reports[#reports+1]=table.concat({...}) end},
        os={execute=function() error(reachedStartup) end}, RUN="/tmp/standalonebase"}
    local init=setfenv(loader,env)()
    env.table=nil -- module() on the firmware does not export the global table library.
    local ok, err=pcall(init,{})
    if baseAlive then assert(not ok and err==reachedStartup) else assert(ok,err) end
end
startWithBase(true)
assert(checked==0 and #reports==0)
startWithBase(false)
assert(checked==1 and reports[1]:find("tcp:9000",1,true))

local connectSource=assert(appletSource:match("(local function connectToLocalServer%b().-)local function pidPath"))
local current,recovered=orphan,0
localServer.connect=function() end
localPlayer.connectToServer=function() error("Unexpected forced local reconnect") end
local manager={callService=function() return current end,
    loadApplet=function() return {getSettings=function() return saved end} end}
local players={getLocalPlayer=function() return localPlayer end,
    setCurrentPlayer=function(_,player) current=player;recovered=recovered+1 end}
local servers={iterate=function()
    local done=false
    return function() if not done then done=true;return 1,localServer end end
end}
local connect=assert(loadstring("local appletManager,Player,SlimServer,ServerMigration,migrationLog,CometReplay=...; local checkedInitialPlayerSelection=false; "
    ..connectSource.." return connectToLocalServer"))(manager,players,servers,migration,{info=function() end}, {bind=function() end})
assert(connect() and current==localPlayer and recovered==1)
assert(connect() and recovered==1)
-- A later genuine user selection must not be pulled back to Base by supervise.
local external={id="external-lms",getName=function() return "Desktop LMS" end}
current={getSlimServer=function() return external end}
assert(not connect() and recovered==1)

local bootstrapIp = "203.0.113.10"
local old = 'settings = {serverUuid="11111111-2222-4333-8444-555555555555",serverInit={ip="' .. bootstrapIp .. '",},serverName="Squeezebox Bootstrap",}'
local updated, changed = migration.migrateSettingsText("SlimDiscovery.lua", old)
assert(changed)
assert(updated:find('serverUuid="' .. migration.LOCAL_UUID .. '"', 1, true))
assert(updated:find('serverInit={ip="127.0.0.1"', 1, true))
assert(updated:find('serverName="StandaloneBase"', 1, true))
assert(not updated:find(bootstrapIp, 1, true))

local unrelatedIp = "192.0.2.20"
local unrelated = 'settings = {serverUuid="other",serverInit={ip="' .. unrelatedIp .. '",},serverName="Living Room LMS",}'
local same, unrelatedChanged = migration.migrateSettingsText("SlimDiscovery.lua", unrelated)
assert(not unrelatedChanged and same == unrelated)

local choose = {poll={ ["255.255.255.255"]="255.255.255.255", [bootstrapIp]=bootstrapIp, [unrelatedIp]=unrelatedIp }}
local discovery = {serverUuid=migration.BOOTSTRAP_UUID,serverName=migration.BOOTSTRAP_NAME,serverInit={ip=bootstrapIp}}
local chooseChanged, discoveryChanged = migration.migrateLiveSettings(choose, discovery)
assert(chooseChanged and discoveryChanged)
assert(choose.poll[bootstrapIp] == nil)
assert(choose.poll[migration.LOCAL_IP] == migration.LOCAL_IP)
assert(choose.poll[unrelatedIp] == unrelatedIp)
assert(discovery.serverUuid == migration.LOCAL_UUID)
assert(discovery.serverName == migration.LOCAL_NAME)

local alreadyChoose = {poll={ [migration.LOCAL_IP]=migration.LOCAL_IP }}
local alreadyDiscovery = {serverUuid=migration.LOCAL_UUID,serverName=migration.LOCAL_NAME,serverInit={ip=migration.LOCAL_IP}}
local chooseAgain, discoveryAgain = migration.migrateLiveSettings(alreadyChoose, alreadyDiscovery)
assert(not chooseAgain and not discoveryAgain)

print("server migration tests passed")
